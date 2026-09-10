// ЫвакОС - реализация графической подсистемы (двойная буферизация + масштаб UI).
//
// На реальном железе фреймбуфер живёт в видеопамяти за шиной PCIe: прямые
// чтения из него катастрофически медленные, а запись пиксель-за-пикселем тоже.
// Поэтому рисуем в back-буфер в обычном ОЗУ (кэшируемое, быстрое), а present()
// одним проходом копирует "грязный" прямоугольник на экран. Заодно интерфейс
// масштабируется (логическое разрешение = экран/scale) - крупнее и быстрее.
#include "framebuffer.hpp"
#include "limine.h"
#include "mem/pmm.hpp"

namespace yvak::fb {

static Framebuffer g_fb;              // ЛОГИЧЕСКИЙ буфер (в нём рисуют все)
static bool g_ready = false;

static volatile u8* g_hw = nullptr;   // настоящий framebuffer (Limine/GOP)
static u64 g_hwW = 0, g_hwH = 0, g_hwPitch = 0;
static int g_scale = 1;
static bool g_db = false;             // активна ли двойная буферизация
static u64 g_backPhys = 0;            // физ. адрес back-буфера (для освобождения при смене масштаба)

// Текущий прямоугольник отсечения. По умолчанию - весь логический буфер.
static i64 g_cx0 = 0, g_cy0 = 0, g_cx1 = 0, g_cy1 = 0;

// "Грязный" прямоугольник в логических координатах.
static u64 g_dx0 = 0, g_dy0 = 0, g_dx1 = 0, g_dy1 = 0;
static bool g_dirty = false;

static void resetDirty() { g_dx0 = ~0ull; g_dy0 = ~0ull; g_dx1 = 0; g_dy1 = 0; g_dirty = false; }

void markDirty(u64 x, u64 y, u64 w, u64 h) {
    if (!g_db || w == 0 || h == 0) return;
    // Координаты приходят и "отрицательными" (окно уехало за левый край и
    // i64 -> u64 завернулось в огромное число) - приводим обратно к знаковым.
    i64 sx = (i64)x, sy = (i64)y, sx1 = sx + (i64)w, sy1 = sy + (i64)h;
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;
    if (sx1 > (i64)g_fb.width)  sx1 = (i64)g_fb.width;
    if (sy1 > (i64)g_fb.height) sy1 = (i64)g_fb.height;
    if (sx >= sx1 || sy >= sy1) return;
    if ((u64)sx  < g_dx0) g_dx0 = (u64)sx;
    if ((u64)sy  < g_dy0) g_dy0 = (u64)sy;
    if ((u64)sx1 > g_dx1) g_dx1 = (u64)sx1;
    if ((u64)sy1 > g_dy1) g_dy1 = (u64)sy1;
    g_dirty = true;
}
void markDirtyAll() {
    if (!g_db) return;
    g_dx0 = 0; g_dy0 = 0; g_dx1 = g_fb.width; g_dy1 = g_fb.height; g_dirty = true;
}
int uiScale() { return g_scale; }

// ---- отсечение ----
void resetClip() { g_cx0 = 0; g_cy0 = 0; g_cx1 = (i64)g_fb.width; g_cy1 = (i64)g_fb.height; }
void setClip(i64 x0, i64 y0, i64 x1, i64 y1) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (i64)g_fb.width)  x1 = (i64)g_fb.width;
    if (y1 > (i64)g_fb.height) y1 = (i64)g_fb.height;
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    g_cx0 = x0; g_cy0 = y0; g_cx1 = x1; g_cy1 = y1;
}
ClipRect getClip() { return { g_cx0, g_cy0, g_cx1, g_cy1 }; }
void restoreClip(const ClipRect& c) { g_cx0 = c.x0; g_cy0 = c.y0; g_cx1 = c.x1; g_cy1 = c.y1; }

bool clipTo(i64& x, i64& y, i64& w, i64& h) {
    i64 x1 = x + w, y1 = y + h;
    if (x  < g_cx0) x  = g_cx0;
    if (y  < g_cy0) y  = g_cy0;
    if (x1 > g_cx1) x1 = g_cx1;
    if (y1 > g_cy1) y1 = g_cy1;
    w = x1 - x; h = y1 - y;
    return w > 0 && h > 0;
}

u32* rowPtr(i64 y) { return reinterpret_cast<u32*>(g_fb.base + (u64)y * g_fb.pitch); }

// Внутренняя проверка "пиксель внутри отсечения" - одна на все примитивы.
static inline bool inClip(i64 x, i64 y) {
    return x >= g_cx0 && x < g_cx1 && y >= g_cy0 && y < g_cy1;
}

bool init(const limine_framebuffer* lfb) {
    if (!lfb || !lfb->address) return false;
    g_hw      = reinterpret_cast<volatile u8*>(lfb->address);
    g_hwW     = lfb->width;
    g_hwH     = lfb->height;
    g_hwPitch = lfb->pitch;

    // До включения двойной буферизации рисуем прямо на экран в нативном разрешении.
    g_fb.base   = const_cast<u8*>(g_hw);
    g_fb.width  = g_hwW;
    g_fb.height = g_hwH;
    g_fb.pitch  = g_hwPitch;
    g_fb.bpp    = lfb->bpp;
    g_fb.red_shift   = lfb->red_mask_shift;
    g_fb.green_shift = lfb->green_mask_shift;
    g_fb.blue_shift  = lfb->blue_mask_shift;
    g_scale = 1; g_db = false;
    resetDirty();
    g_ready = (g_fb.bpp == 32);
    resetClip();
    return g_ready;
}

bool initRaw(u8* base, u64 width, u64 height, u64 pitch, u16 bpp,
             u8 rShift, u8 gShift, u8 bShift) {
    if (!base || bpp != 32) return false;
    g_hw      = base;
    g_hwW     = width;
    g_hwH     = height;
    g_hwPitch = pitch;

    g_fb.base   = base;
    g_fb.width  = width;
    g_fb.height = height;
    g_fb.pitch  = pitch;
    g_fb.bpp    = bpp;
    g_fb.red_shift   = rShift;
    g_fb.green_shift = gShift;
    g_fb.blue_shift  = bShift;
    g_scale = 1; g_db = false;
    resetDirty();
    g_ready = true;
    resetClip();
    return true;
}

void enableDoubleBuffer() {
    if (!g_ready) return;
    // Масштаб интерфейса: целимся в ~540-720 логических строк (крупный, но рабочий UI).
    int scale = 1;
    if (g_hwH >= 1000) scale = 2;     // 1080p -> логика 960×540
    if (g_hwH >= 1700) scale = 3;     // если вдруг 4К проскочило -> логика ~1280×720

    u64 lw = g_hwW / scale, lh = g_hwH / scale;
    u64 pitch = lw * 4;
    u64 bytes = pitch * lh;
    u64 pages = (bytes + 4095) / 4096;
    u64 phys = pmm::allocContiguous(pages);
    if (!phys) return;                // нет памяти - остаёмся в прямом режиме

    g_backPhys  = phys;
    g_fb.base   = reinterpret_cast<u8*>(pmm::phys2virt(phys));
    g_fb.width  = lw;
    g_fb.height = lh;
    g_fb.pitch  = pitch;
    g_scale = scale;
    g_db = true;

    fillSpan(reinterpret_cast<u32*>(g_fb.base), 0, bytes / 4);
    resetClip();
    markDirtyAll();
    present();
}

// Сменить масштаб интерфейса на лету: выделяем новый back-буфер, освобождаем старый.
bool setScale(int s) {
    if (!g_db || s < 1 || s > 3 || s == g_scale) return false;
    u64 lw = g_hwW / s, lh = g_hwH / s, pitch = lw * 4;
    u64 bytes = pitch * lh, pages = (bytes + 4095) / 4096;
    u64 phys = pmm::allocContiguous(pages);
    if (!phys) return false;                       // нет памяти - оставляем как было

    u64 oldBytes = g_fb.pitch * g_fb.height;
    u64 oldPages = (oldBytes + 4095) / 4096;
    for (u64 i = 0; i < oldPages; ++i) pmm::free(g_backPhys + i * 4096);

    g_backPhys  = phys;
    g_fb.base   = reinterpret_cast<u8*>(pmm::phys2virt(phys));
    g_fb.width  = lw;
    g_fb.height = lh;
    g_fb.pitch  = pitch;
    g_scale     = s;
    fillSpan(reinterpret_cast<u32*>(g_fb.base), 0, bytes / 4);
    resetClip();
    markDirtyAll();
    return true;
}

// Выталкивание на экран - самое горячее место всей графики: за кадр сюда
// проезжает до двух миллионов пикселей. Поэтому три отдельные ветки вместо
// одного общего цикла, и везде 64-битные записи парами (на -mno-sse это
// максимум, что можно выжать без векторных регистров).
void present() {
    if (!g_db || !g_dirty) return;
    const int s = g_scale;
    const u64 x0 = g_dx0, y0 = g_dy0, x1 = g_dx1, y1 = g_dy1;
    const u64 n = x1 - x0;

    for (u64 y = y0; y < y1; ++y) {
        const u32* src = reinterpret_cast<const u32*>(g_fb.base + y * g_fb.pitch) + x0;
        for (int sy = 0; sy < s; ++sy) {
            u64 hy = y * s + sy;
            if (hy >= g_hwH) break;
            volatile u32* dst = reinterpret_cast<volatile u32*>(g_hw + hy * g_hwPitch) + x0 * s;
            if (s == 1) {
                // Строка копируется как есть: парами по 8 байт.
                if ((((u64)dst | (u64)src) & 7) == 0) {          // обе строки выровнены
                    // rep movsq: на реальном железе фреймбуфер живёт за PCIe и
                    // отображён как write-combining, а строковая пересылка - ровно
                    // то, ради чего WC-буферы и придуманы: процессор набирает
                    // полную 64-байтную строку и отдаёт её одной транзакцией.
                    // Ручной цикл по 8 байт этого не даёт (dst volatile - компилятор
                    // обязан выполнить каждую запись отдельно). В QEMU разницы нет
                    // (там фреймбуфер - обычная память), на железе она кратная.
                    u64 pairs = n / 2;
                    asm volatile("cld; rep movsq"
                                 : "+D"(dst), "+S"(src), "+c"(pairs)
                                 :
                                 : "memory");
                    if (n & 1) reinterpret_cast<volatile u32*>(dst)[0] = *src;
                } else {
                    for (u64 k = 0; k < n; ++k) dst[k] = src[k];
                }
            } else if (s == 2) {
                // Каждый пиксель удваивается по горизонтали - это ровно одно
                // 64-битное слово, так что записей вдвое меньше, чем пикселей.
                volatile u64* d64 = reinterpret_cast<volatile u64*>(dst);
                for (u64 k = 0; k < n; ++k) {
                    u64 c = src[k];
                    d64[k] = c | (c << 32);
                }
            } else {
                u64 i = 0;
                for (u64 k = 0; k < n; ++k) {
                    u32 c = src[k];
                    for (int sx = 0; sx < s; ++sx) dst[i++] = c;
                }
            }
        }
    }
    resetDirty();
}

const Framebuffer& get() { return g_fb; }
bool ready() { return g_ready; }

u32 pack(u8 r, u8 g, u8 b) {
    return (static_cast<u32>(r) << g_fb.red_shift)
         | (static_cast<u32>(g) << g_fb.green_shift)
         | (static_cast<u32>(b) << g_fb.blue_shift);
}

u32 packHex(u32 rgb) {
    return pack((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

void fillSpan(u32* p, u32 color, u64 n) {
    u64 i = 0;
    if (((u64)p & 7) && n) { p[0] = color; i = 1; }   // довести до выравнивания
    const u64 pair = (u64)color | ((u64)color << 32);
    u64* p64 = reinterpret_cast<u64*>(p + i);
    u64 pairs = (n - i) / 2;
    for (u64 k = 0; k < pairs; ++k) p64[k] = pair;
    for (u64 k = i + pairs * 2; k < n; ++k) p[k] = color;
}

void putPixel(u64 x, u64 y, u32 color) {
    if (!g_ready) return;
    i64 sx = (i64)x, sy = (i64)y;
    if (!inClip(sx, sy)) return;
    rowPtr(sy)[sx] = color;
    markDirty(x, y, 1, 1);
}

void fillRect(u64 x, u64 y, u64 w, u64 h, u32 color) {
    if (!g_ready) return;
    i64 cx = (i64)x, cy = (i64)y, cw = (i64)w, ch = (i64)h;
    if (!clipTo(cx, cy, cw, ch)) return;
    for (i64 yy = cy; yy < cy + ch; ++yy) fillSpan(rowPtr(yy) + cx, color, (u64)cw);
    markDirty((u64)cx, (u64)cy, (u64)cw, (u64)ch);
}

void clear(u32 color) {
    fillRect(0, 0, g_fb.width, g_fb.height, color);
}

void blitScaled(i64 dstX, i64 dstY, i64 dstW, i64 dstH,
                const u32* src, int srcW, int srcH) {
    if (!g_ready || !src || srcW <= 0 || srcH <= 0 || dstW <= 0 || dstH <= 0) return;
    i64 cx = dstX, cy = dstY, cw = dstW, ch = dstH;
    if (!clipTo(cx, cy, cw, ch)) return;

    // Колонки-источники считаем один раз: деление во внутреннем цикле по
    // площади окна - это заметно, особенно когда программа шлёт кадры подряд.
    static int colSrc[4096];
    i64 n = cw; if (n > 4096) n = 4096;
    const i64 skipX = cx - dstX;
    for (i64 i = 0; i < n; ++i)
        colSrc[i] = (int)(((u64)(i + skipX) * (u64)srcW) / (u64)dstW);

    for (i64 j = 0; j < ch; ++j) {
        int sy = (int)(((u64)(j + cy - dstY) * (u64)srcH) / (u64)dstH);
        if (sy >= srcH) sy = srcH - 1;
        const u32* srow = src + (u64)sy * (u64)srcW;
        u32* drow = rowPtr(cy + j) + cx;
        for (i64 i = 0; i < n; ++i) drow[i] = srow[colSrc[i]];
    }
    markDirty((u64)cx, (u64)cy, (u64)cw, (u64)ch);
}

namespace {
inline u8 clamp255(int v) { return v < 0 ? 0 : (v > 255 ? 255 : (u8)v); }

// Целочисленный корень (метод Ньютона) - во freestanding-ядре нет FPU
// (сборка идёт с -mgeneral-regs-only/-mno-sse), поэтому sqrt() недоступен.
u32 isqrt(u32 n) {
    if (n == 0) return 0;
    u32 x = n, y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + n / x) / 2; }
    return x;
}
} // namespace

u32 blendPacked(u32 srcPacked, u32 dstPacked, u8 alpha, u8 rShift, u8 gShift, u8 bShift) {
    if (alpha == 0) return dstPacked;
    if (alpha == 255) return srcPacked;
    auto ch = [&](u8 shift) -> u8 {
        u8 s = (srcPacked >> shift) & 0xFF;
        u8 d = (dstPacked >> shift) & 0xFF;
        // (x * a + 128) >> 8 с добавкой - деления на 255 без самого деления:
        // на каждый пиксель текста это заметная разница.
        u32 v = (u32)s * alpha + (u32)d * (255 - alpha);
        return (u8)((v + 128 + ((v + 128) >> 8)) >> 8);
    };
    return (static_cast<u32>(ch(rShift)) << rShift)
         | (static_cast<u32>(ch(gShift)) << gShift)
         | (static_cast<u32>(ch(bShift)) << bShift);
}

void blendPixel(u64 x, u64 y, u32 srcPacked, u8 alpha) {
    if (!g_ready || alpha == 0) return;
    i64 sx = (i64)x, sy = (i64)y;
    if (!inClip(sx, sy)) return;
    u32* p = rowPtr(sy) + sx;
    *p = blendPacked(srcPacked, *p, alpha, g_fb.red_shift, g_fb.green_shift, g_fb.blue_shift);
    markDirty(x, y, 1, 1);
}

// corners: бит 0 = верх-лево, 1 = верх-право, 2 = низ-лево, 3 = низ-право.
void fillRoundedRect(u64 x, u64 y, u64 w, u64 h, u32 radius, u32 colorPacked, u8 corners) {
    if (!g_ready || w == 0 || h == 0) return;
    u64 maxR = (w < h ? w : h) / 2;
    u64 r = radius > maxR ? maxR : radius;
    if (r == 0) { fillRect(x, y, w, h, colorPacked); return; }

    if (h > 2 * r) fillRect(x, y + r, w, h - 2 * r, colorPacked);       // средняя полоса
    if (w > 2 * r) fillRect(x + r, y, w - 2 * r, r, colorPacked);       // верх без углов
    if (w > 2 * r) fillRect(x + r, y + h - r, w - 2 * r, r, colorPacked); // низ без углов

    struct Corner { u64 bx, by, innerX, innerY; bool round; };
    Corner cs[4] = {
        { x,         y,         x + r - 1,     y + r - 1,     (bool)(corners & 1) },
        { x + w - r, y,         x + w - r,     y + r - 1,     (bool)(corners & 2) },
        { x,         y + h - r, x + r - 1,     y + h - r,     (bool)(corners & 4) },
        { x + w - r, y + h - r, x + w - r,     y + h - r,     (bool)(corners & 8) },
    };
    for (const auto& c : cs) {
        if (!c.round) { fillRect(c.bx, c.by, r, r, colorPacked); continue; }
        for (u64 j = 0; j < r; ++j) {
            u64 py = c.by + j;
            i64 dj = (i64)py - (i64)c.innerY;
            for (u64 i = 0; i < r; ++i) {
                u64 px = c.bx + i;
                i64 di = (i64)px - (i64)c.innerX;
                u32 d2 = (u32)(di * di + dj * dj);
                u32 dist = isqrt(d2);
                if (dist + 1 <= r) { fb::putPixel(px, py, colorPacked); }
                else if (dist <= r) {
                    u8 alpha = clamp255((int)((r - dist) * 255));
                    fb::blendPixel(px, py, colorPacked, alpha);
                }
                // dist > r: снаружи скругления, не рисуем (прозрачно)
            }
        }
    }
}

// Тень offset'ит прямоугольник виджета на несколько пикселей вниз-вправо; сам
// виджет рисуется поверх и перекрывает бОльшую часть тени, наружу выглядывают
// только тонкие полоски справа/снизу (+ уголок) - их и рисуем, а не всю
// площадь w*h, иначе перерисовка окна при перетаскивании была бы дорогой.
//
// Полоски идут построчно с отсечением на всю строку сразу, а не вызовом
// blendPixel на каждый пиксель: раньше на одно окно тут набегало под десять
// тысяч вызовов, и это было видно глазом при перетаскивании.
void drawSoftShadow(u64 x, u64 y, u64 w, u64 h, u32 radius, u8 baseAlpha, int layers) {
    if (!g_ready || layers <= 0 || w == 0 || h == 0) return;
    (void)radius; // угловое скругление тени не критично на смазанном крае - пропускаем
    static const u8 kFalloff[4] = { 40, 28, 18, 10 };
    const u32 black = 0;
    const u8 rs = g_fb.red_shift, gs = g_fb.green_shift, bs = g_fb.blue_shift;

    auto strip = [&](i64 sx, i64 sy, i64 sw, i64 sh, u8 a) {
        if (!clipTo(sx, sy, sw, sh)) return;
        for (i64 yy = sy; yy < sy + sh; ++yy) {
            u32* row = rowPtr(yy) + sx;
            for (i64 xx = 0; xx < sw; ++xx) row[xx] = blendPacked(black, row[xx], a, rs, gs, bs);
        }
        markDirty((u64)sx, (u64)sy, (u64)sw, (u64)sh);
    };

    for (int i = 0; i < layers && i < 4; ++i) {
        i64 off = i + 1;
        u8 a = (u8)(((u32)baseAlpha * kFalloff[i]) / kFalloff[0]);
        strip((i64)x + (i64)w, (i64)y + off, off, (i64)h, a);          // правая полоска
        strip((i64)x + off, (i64)y + (i64)h, (i64)w, off, a);          // нижняя полоска
    }
}

} // namespace yvak::fb
