// ЫвакОС - реализация графической подсистемы (двойная буферизация + масштаб UI).

#include "framebuffer.hpp"
#include "limine.h"
#include "mem/pmm.hpp"
#include "cpu/pit.hpp"
#include "lib/scale_row.hpp"

namespace yvak::fb {
static Framebuffer g_fb;
static bool g_ready = false;
// base это кадр, в который сейчас пишем. С переворотом он меняется местами с spare.
struct OutputTarget {
    Output info; volatile u8* base; u64 pitch; u8 r, g, b; OutputPixels area;
    volatile u8* spare; int head, buffer; bool touched, pending, writeBoth;
};
static OutputTarget g_outputs[MAX_OUTPUTS];
// Таблицы столбцов для дробного масштаба (lib/scale_row.hpp): какой точке холста какой
// столбец экрана. Строятся при смене раскладки; размеры рядом - чтобы вывод не взял
// таблицу от прошлой раскладки.
static constexpr int MAX_SCALE_W = 8192;
static u32 g_colTab[MAX_OUTPUTS][MAX_SCALE_W];
static int g_colTabOut[MAX_OUTPUTS], g_colTabSrc[MAX_OUTPUTS];
static int g_outputCount = 0;
static bool g_layout = false;
static RowCopy g_rowCopy = nullptr;
static RowHalve g_rowHalve = nullptr;
static ScaleChunk g_scaleChunk = nullptr;
void setScaleChunk(ScaleChunk f) { g_scaleChunk = f; }

static CardBlit g_cardBlit = nullptr;
void setCardBlit(CardBlit blit) { g_cardBlit = blit; }
void setRowFunctions(RowCopy copy, RowHalve halve) { g_rowCopy = copy; g_rowHalve = halve; }

static int g_logicalW = 0, g_logicalH = 0;

int outputCount() { return g_outputCount; }
OutputPixels outputPixels(int i) { return i >= 0 && i < g_outputCount ? g_outputs[i].area : OutputPixels{}; }
bool layoutActive() { return g_layout; }
const Output* output(int i) { return i >= 0 && i < g_outputCount ? &g_outputs[i].info : nullptr; }
int primaryOutput() {
    for (int i = 0; i < g_outputCount; ++i)
        if (g_outputs[i].info.config.enabled && g_outputs[i].info.config.primary) return i;
    return 0;
}
int secondaryOutput() {
    int primary = primaryOutput();
    for (int i = 0; i < g_outputCount; ++i) if (i != primary && g_outputs[i].info.config.enabled) return i;
    return -1;
}
int outputAt(int x, int y) {
    for (int i = 0; i < g_outputCount; ++i) {
        const auto& c = g_outputs[i].info.config;
        if (c.enabled && x >= c.x && y >= c.y && x < c.x + c.width && y < c.y + c.height) return i;
    }
    return -1;
}
void constrainPointer(int& x, int& y) {
    if (!g_layout || outputAt(x, y) >= 0) return;
    i64 best = 0x7fffffffffffffffLL;
    int bx = x, by = y;
    for (int i = 0; i < g_outputCount; ++i) {
        const auto& c = g_outputs[i].info.config;
        if (!c.enabled) continue;
        int nx = x < c.x ? c.x : x >= c.x + c.width ? c.x + c.width - 1 : x;
        int ny = y < c.y ? c.y : y >= c.y + c.height ? c.y + c.height - 1 : y;
        i64 d = (i64)(nx-x)*(nx-x) + (i64)(ny-y)*(ny-y);
        if (d < best) { best = d; bx = nx; by = ny; }
    }
    x = bx; y = by;
}

void initOutputs(const limine_framebuffer_response* response) {
    g_outputCount = 0; g_layout = false;
    if (!response || !response->framebuffers) return;
    int x = 0;
    for (u64 i = 0; i < response->framebuffer_count && g_outputCount < MAX_OUTPUTS; ++i) {
        const auto* f = response->framebuffers[i];
        if (!f || !f->address || f->bpp != 32 || !f->width || !f->height ||
            f->width > 16384 || f->height > 8192 || f->pitch < f->width * 4 ||
            f->red_mask_size != 8 || f->green_mask_size != 8 || f->blue_mask_size != 8 ||
            f->red_mask_shift > 24 || f->green_mask_shift > 24 || f->blue_mask_shift > 24) continue;
        bool duplicate = false;
        for (int j = 0; j < g_outputCount; ++j) if (g_outputs[j].base == f->address) duplicate = true;
        if (duplicate) continue;
        auto& o = g_outputs[g_outputCount]; o = {};
        o.base = static_cast<volatile u8*>(f->address); o.pitch = f->pitch;
        o.r = f->red_mask_shift; o.g = f->green_mask_shift; o.b = f->blue_mask_shift;
        o.info.nativeWidth = (int)f->width; o.info.nativeHeight = (int)f->height;
        char fallback[] = "Display 1"; fallback[8] += g_outputCount;
        for (int k = 0; fallback[k]; ++k) o.info.name[k] = fallback[k];
        // Базовый блок EDID: сначала контрольная сумма, потом имя монитора.
        const u8* edid = static_cast<const u8*>(f->edid);
        if (edid && f->edid_size >= 128 && edid[0] == 0 && edid[1] == 255 && edid[7] == 0) {
            u8 sum = 0; for (int k = 0; k < 128; ++k) sum += edid[k];
            if (!sum) for (int k = 54; k <= 108; k += 18) {
                if (edid[k] || edid[k+1] || edid[k+2] || edid[k+3] != 0xfc) continue;
                int n = 0;
                for (int j = 5; j < 18 && edid[k+j] >= 32 && edid[k+j] <= 126; ++j) o.info.name[n++] = edid[k+j];
                while (n && o.info.name[n-1] == ' ') --n;
                if (n) o.info.name[n] = 0;
            }
        }
        if (response->revision >= 1 && f->modes)
            for (u64 k = 0; k < f->mode_count && o.info.modeCount < Output::MAX_MODES; ++k) {
                const auto* m = f->modes[k];
                if (!m || m->bpp != 32 || m->width < 800 || m->height < 600 || m->width > 16384 || m->height > 8192) continue;
                bool seen = false;
                for (int j = 0; j < o.info.modeCount; ++j)
                    if (o.info.modeWidth[j] == (int)m->width && o.info.modeHeight[j] == (int)m->height) seen = true;
                if (seen) continue;
                o.info.modeWidth[o.info.modeCount] = (int)m->width;
                o.info.modeHeight[o.info.modeCount++] = (int)m->height;
            }
        o.info.config = {x, 0, (int)f->width, (int)f->height, 0, 0, true, g_outputCount == 0};
        x += (int)f->width;
        ++g_outputCount;
    }
}

static volatile u8* g_hw = nullptr;
static u64 g_hwW = 0, g_hwH = 0, g_hwPitch = 0;
static int g_scale = 1;
static bool g_db = false;
static u64 g_backPhys = 0;

static u8 g_hwR = 16, g_hwG = 8, g_hwB = 0;
static bool g_swizzle = false;

static bool g_filter = false;
// Таблицы ночного света. Полосы кадра выводят несколько ядер, и пока ползунок тепла
// переписывал таблицу на месте, половина полосы уходила по старой, половина по новой.
// Теперь новая собирается во втором буфере, а выводу подменяется указатель.
struct ColorLut { u8 r[256], g[256], b[256]; };
static ColorLut g_luts[2];
static const ColorLut* volatile g_lut = &g_luts[0];

static i64 g_cx0 = 0, g_cy0 = 0, g_cx1 = 0, g_cy1 = 0;

static u64 g_dx0 = 0, g_dy0 = 0, g_dx1 = 0, g_dy1 = 0;
static bool g_dirty = false;

static void resetDirty() { g_dx0 = ~0ull; g_dy0 = ~0ull; g_dx1 = 0; g_dy1 = 0; g_dirty = false; }

void markDirty(u64 x, u64 y, u64 w, u64 h) {
    if (!g_db || w == 0 || h == 0) return;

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
u64 hwWidth() { return g_hwW; }
u64 hwHeight() { return g_hwH; }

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

static inline bool inClip(i64 x, i64 y) {
    return x >= g_cx0 && x < g_cx1 && y >= g_cy0 && y < g_cy1;
}

volatile u8* hwBase() { return g_hw; }
u64 hwPitch() { return g_hwPitch; }

struct PendingOutput { volatile u8* base; u64 pitch; int w, h, mmW, mmH; char name[32]; OutputCaps caps; volatile bool ready; };
static PendingOutput g_pendingOutput, g_pendingPrimary;

static void fillPending(PendingOutput& p, volatile u8* base, u64 pitch, int width, int height, const char* name, int mmWidth, int mmHeight, const OutputCaps& caps) {
    p.caps = caps;
    p.base = base; p.pitch = pitch; p.w = width; p.h = height; p.mmW = mmWidth; p.mmH = mmHeight;
    int n = 0;
    for (; name[n] && n < 31; ++n) p.name[n] = name[n];
    p.name[n] = 0;
    p.ready = true;
}

void queueOutput(volatile u8* base, u64 pitch, int width, int height, const char* name, int mmWidth, int mmHeight, const OutputCaps& caps) {
    fillPending(g_pendingOutput, base, pitch, width, height, name, mmWidth, mmHeight, caps);
}

void queuePrimaryFrame(volatile u8* base, u64 pitch, int width, int height, const char* name, int mmWidth, int mmHeight, const OutputCaps& caps) {
    fillPending(g_pendingPrimary, base, pitch, width, height, name, mmWidth, mmHeight, caps);
}

bool init(const limine_framebuffer* lfb) {
    if (!lfb || !lfb->address) return false;
    g_hw      = reinterpret_cast<volatile u8*>(lfb->address);
    g_hwW     = lfb->width;
    g_hwH     = lfb->height;
    g_hwPitch = lfb->pitch;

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

static constexpr u64 MAX_BACK_PIXELS = 64*1024*1024;

// Режим повтора: экран с той же областью и плотностью показывает ту же колонку холста.
static int mirrorOf(const OutputConfig* c, const int* density, int i) {
    for (int j = 0; j < i; ++j) {
        if (!c[j].enabled || density[j] != density[i]) continue;
        if (c[j].x == c[i].x && c[j].y == c[i].y && c[j].width == c[i].width && c[j].height == c[i].height) return j;
    }
    return -1;
}

// Монитор крупнее своей логической области: кадр для него рисуется вдвое подробнее.
static int densityOf(const OutputConfig& c, const Output& info) {
    int rw = c.rotation & 1 ? info.nativeHeight : info.nativeWidth;
    int rh = c.rotation & 1 ? info.nativeWidth : info.nativeHeight;
    return rw > c.width && rh > c.height ? 2 : 1;
}

int logicalWidth() { return g_layout ? g_logicalW : (int)(g_fb.width / g_scale); }
int logicalHeight() { return g_layout ? g_logicalH : (int)(g_fb.height / g_scale); }

// Размер картинки на экране (без полей) - так же, как считает вывод.
static void viewOf(const OutputTarget& o, int& vw, int& vh) {
    const auto& c = o.info.config;
    int aw = c.width * o.area.k, ah = c.height * o.area.k;
    int pw = o.info.nativeWidth, ph = o.info.nativeHeight;
    int rw = c.rotation & 1 ? ph : pw, rh = c.rotation & 1 ? pw : ph;
    vw = rw; vh = rh;
    if (!c.fit && aw > 0 && ah > 0) {
        if ((i64)rw * ah > (i64)rh * aw) vw = (int)((i64)rh * aw / ah);
        else vh = (int)((i64)rw * ah / aw);
    }
}

static void buildScaleTable(int i) {
    const OutputTarget& o = g_outputs[i];
    g_colTabOut[i] = g_colTabSrc[i] = 0;
    if (!o.info.config.enabled || o.info.config.rotation) return;
    int vw, vh;
    viewOf(o, vw, vh);
    int aw = o.info.config.width * o.area.k;
    if (vw < 1 || vw > MAX_SCALE_W || aw < 2) return;
    scale::buildColumns(g_colTab[i], vw, aw);
    g_colTabSrc[i] = aw;
    g_colTabOut[i] = vw;
}

bool configureOutputs(const OutputConfig* configs, int count) {
    if (!g_db || !configs || count != g_outputCount || count < 1) return false;
    OutputConfig c[MAX_OUTPUTS];
    int minX = 16384, minY = 8192, maxX = -16384, maxY = -8192, active = 0, primary = 0;
    for (int i = 0; i < count; ++i) {
        c[i] = configs[i];
        if (!c[i].enabled) continue;
        if (c[i].width < 1 || c[i].height < 1 || c[i].width > 16384 || c[i].height > 8192 ||
            c[i].x < -16384 || c[i].x > 16384 || c[i].y < -8192 || c[i].y > 8192 ||
            c[i].rotation < 0 || c[i].rotation > 3 || c[i].fit < 0 || c[i].fit > 1) return false;
        ++active; if (c[i].primary) ++primary;
        if (c[i].x < minX) minX = c[i].x;
        if (c[i].y < minY) minY = c[i].y;
        if (c[i].x + c[i].width > maxX) maxX = c[i].x + c[i].width;
        if (c[i].y + c[i].height > maxY) maxY = c[i].y + c[i].height;
    }
    int logicalW = maxX - minX, logicalH = maxY - minY;
    if (!active || primary != 1 || logicalW < 1 || logicalH < 1 || logicalW > 16384 || logicalH > 8192) return false;
    // Масштаб задаётся размером логического экрана в схеме. Если хоть один монитор
    // крупнее своей логической области, кадр рисуется вдвое подробнее и сводится к его
    // пикселям уже на выводе. Раньше кадр был логического размера и растягивался:
    // отсюда лесенка на буквах и скруглениях при 200%.
    int density[MAX_OUTPUTS], w = 0, h = 0, scale = 1;
    for (int pass = 0; pass < 2; ++pass) {
        w = h = 0; scale = 1;
        for (int i = 0; i < count; ++i) {
            density[i] = pass ? 1 : densityOf(c[i], g_outputs[i].info);
            if (!c[i].enabled) continue;
            if (mirrorOf(c, density, i) < 0) w += c[i].width * density[i];
            int rows = c[i].height * density[i];
            if (rows > h) h = rows;
            if (density[i] > scale) scale = density[i];
        }
        if ((u64)w*h <= MAX_BACK_PIXELS) break;
    }
    if ((u64)w*h > MAX_BACK_PIXELS) return false;
    u64 bytes = (u64)w*h*4, phys = pmm::allocContiguous((bytes + 4095) / 4096);
    if (!phys) return false;
    u64 oldPhys = g_backPhys, oldPages = (g_fb.pitch*g_fb.height + 4095) / 4096;
    g_backPhys = phys; g_fb.base = static_cast<u8*>(pmm::phys2virt(phys));
    g_fb.width = w; g_fb.height = h; g_fb.pitch = (u64)w*4;
    g_scale = scale;
    g_logicalW = logicalW; g_logicalH = logicalH;
    int columnX = 0;
    for (int i = 0; i < count; ++i) {
        c[i].x -= minX; c[i].y -= minY;
        g_outputs[i].info.config = c[i];
        int same = c[i].enabled ? mirrorOf(c, density, i) : -1;
        if (same >= 0) { g_outputs[i].area = g_outputs[same].area; }
        else {
            g_outputs[i].area = OutputPixels{ columnX, 0, density[i] };
            if (c[i].enabled) columnX += c[i].width * density[i];
        }
        // Поля и выключенные экраны очищаем сразу.
        auto& o = g_outputs[i];
        for (int y = 0; y < o.info.nativeHeight; ++y) {
            auto* row = reinterpret_cast<volatile u32*>(o.base + y * o.pitch);
            for (int x = 0; x < o.info.nativeWidth; ++x) row[x] = 0;
        }
    }
    for (int i = 0; i < count; ++i) buildScaleTable(i);
    g_layout = true;
    fillSpan(reinterpret_cast<u32*>(g_fb.base), 0, bytes/4);
    for (u64 i = 0; i < oldPages; ++i) pmm::free(oldPhys + i*4096);
    resetClip(); markDirtyAll();
    return true;
}

void enableDoubleBuffer() {
    if (!g_ready) return;

    int scale = 1;
    if (g_hwH >= 1800) scale = 2;

    // Задний буфер всегда размером с экран. Раньше при 200% он был вдвое меньше, а на
    // выводе каждая точка просто удваивалась: отсюда лесенка на буквах и скруглениях.
    // Теперь масштаб это только число для рисования, см. ui::Painter.
    u64 lw = g_hwW, lh = g_hwH;
    u64 pitch = lw * 4;
    u64 bytes = pitch * lh;
    u64 pages = (bytes + 4095) / 4096;
    u64 phys = pmm::allocContiguous(pages);
    if (!phys) return;

    g_backPhys  = phys;
    g_fb.base   = reinterpret_cast<u8*>(pmm::phys2virt(phys));
    g_fb.width  = lw;
    g_fb.height = lh;
    g_fb.pitch  = pitch;
    g_scale = scale;
    g_db = true;
    g_hwR = g_fb.red_shift; g_hwG = g_fb.green_shift; g_hwB = g_fb.blue_shift;
    g_swizzle = !(g_hwR == 16 && g_hwG == 8 && g_hwB == 0);
    g_fb.red_shift = 16; g_fb.green_shift = 8; g_fb.blue_shift = 0;

    fillSpan(reinterpret_cast<u32*>(g_fb.base), 0, bytes / 4);
    resetClip();
    markDirtyAll();
    if (g_outputCount) {
        OutputConfig c[MAX_OUTPUTS]; int x = 0;
        for (int i = 0; i < g_outputCount; ++i) {
            c[i] = g_outputs[i].info.config;
            c[i].width /= scale; c[i].height /= scale; c[i].x = x;
            x += c[i].width;
        }
        configureOutputs(c, g_outputCount);
    }
    present();
}

bool setScale(int s) {
    if (!g_db || s < 1 || s > 3 || s == g_scale) return false;
    if (g_outputCount) {
        OutputConfig c[MAX_OUTPUTS]; int x = 0;
        for (int i = 0; i < g_outputCount; ++i) {
            c[i] = g_outputs[i].info.config;
            c[i].width = g_outputs[i].info.nativeWidth / s;
            c[i].height = g_outputs[i].info.nativeHeight / s;
            c[i].x = x; c[i].y = 0; c[i].rotation = 0;
            if (c[i].enabled) x += c[i].width;
        }
        return configureOutputs(c, g_outputCount);
    }
    g_scale = s;
    markDirtyAll();
    return true;
}

static void presentArea(u64 x0, u64 y0, u64 x1, u64 y1);

void setColorFilter(int warmth, int dim) {
    if (warmth < 0) warmth = 0;
    if (warmth > 100) warmth = 100;
    if (dim < 0) dim = 0;
    if (dim > 80) dim = 80;

    u32 kr = 256, kg = 256 - (u32)warmth * 70 / 100, kb = 256 - (u32)warmth * 170 / 100;
    u32 kd = 256 - (u32)dim * 256 / 100;
    ColorLut& next = g_lut == &g_luts[0] ? g_luts[1] : g_luts[0];
    for (u32 i = 0; i < 256; ++i) {
        next.r[i] = (u8)(i * kr / 256 * kd / 256);
        next.g[i] = (u8)(i * kg / 256 * kd / 256);
        next.b[i] = (u8)(i * kb / 256 * kd / 256);
    }
    __atomic_store_n(&g_lut, &next, __ATOMIC_RELEASE);
    g_filter = warmth > 0 || dim > 0;
    markDirtyAll();
}

// Рабочий стол выводит кадр через presentRect, поэтому из present() сюда никогда не
// заходили: на втором мониторе оставались тестовые полосы драйвера.
static void takePrimaryFrame() {
    g_pendingPrimary.ready = false;
    auto& o = g_outputs[primaryOutput()];
    o.base = g_pendingPrimary.base; o.pitch = g_pendingPrimary.pitch;
    o.r = 16; o.g = 8; o.b = 0;
    o.info.nativeWidth = o.info.config.width = g_pendingPrimary.w;
    o.info.nativeHeight = o.info.config.height = g_pendingPrimary.h;
    o.info.mmWidth = g_pendingPrimary.mmW; o.info.mmHeight = g_pendingPrimary.mmH;
    o.info.milliHz = g_pendingPrimary.caps.milliHz;
    o.spare = g_pendingPrimary.caps.spare; o.head = g_pendingPrimary.caps.head;
    int k = 0;
    for (; k < 31 && g_pendingPrimary.name[k]; ++k) o.info.name[k] = g_pendingPrimary.name[k];
    o.info.name[k] = 0;
}

bool attachPendingOutput() {
    if (!g_db) return false;
    bool primary = g_pendingPrimary.ready && g_outputCount > 0;
    if (primary) takePrimaryFrame();
    if (!g_pendingOutput.ready || g_outputCount >= MAX_OUTPUTS) {
        if (!primary) return false;
        OutputConfig one[MAX_OUTPUTS];
        for (int i = 0; i < g_outputCount; ++i) one[i] = g_outputs[i].info.config;
        return configureOutputs(one, g_outputCount);
    }
    g_pendingOutput.ready = false;
    int right = 0;
    for (int i = 0; i < g_outputCount; ++i) {
        const auto& c = g_outputs[i].info.config;
        if (c.enabled && c.x + c.width > right) right = c.x + c.width;
    }
    auto& o = g_outputs[g_outputCount]; o = {};
    o.base = g_pendingOutput.base; o.pitch = g_pendingOutput.pitch;
    o.r = 16; o.g = 8; o.b = 0;
    o.info.nativeWidth = g_pendingOutput.w; o.info.nativeHeight = g_pendingOutput.h;
    o.info.mmWidth = g_pendingOutput.mmW; o.info.mmHeight = g_pendingOutput.mmH;
    o.info.milliHz = g_pendingOutput.caps.milliHz;
    o.spare = g_pendingOutput.caps.spare; o.head = g_pendingOutput.caps.head;
    for (int k = 0; k < 31 && g_pendingOutput.name[k]; ++k) o.info.name[k] = g_pendingOutput.name[k];
    o.info.config = { right, 0, g_pendingOutput.w, g_pendingOutput.h, 0, 0, true, false };
    ++g_outputCount;
    OutputConfig c[MAX_OUTPUTS];
    for (int i = 0; i < g_outputCount; ++i) c[i] = g_outputs[i].info.config;
    if (configureOutputs(c, g_outputCount)) return true;
    --g_outputCount;
    return false;
}

static const FlipOps* g_flipOps = nullptr;
static bool g_flip = false;
static u64 g_flipAt = 0, g_flipSeen = 0;
constexpr u64 FLIP_TIMEOUT_MS = 250;

void setFlipOps(const FlipOps* ops) { g_flipOps = ops; }
static const CursorOps* g_cursorOps = nullptr;
static const PlaneOps* g_planeOps = nullptr;
void setCursorOps(const CursorOps* ops) { g_cursorOps = ops; }
const CursorOps* cursorOps() { return g_cursorOps; }
void setPlaneOps(const PlaneOps* ops) { g_planeOps = ops; }
const PlaneOps* planeOps() { return g_planeOps; }

void copyToCard(volatile u8* to, const u32* from, int width, int height, int pitch, int stride) {
    for (int y = 0; y < height; ++y) {
        auto* dst = reinterpret_cast<volatile u32*>(to + (u64)y * pitch);
        const u32* src = from + (u64)y * stride;
        if (g_rowCopy) g_rowCopy(dst, src, (u64)width);
        else for (int x = 0; x < width; ++x) dst[x] = src[x];
    }
}
bool flipEnabled() { return g_flip; }
u64 lastFlipMs() { return g_flipSeen; }

bool flipSupported() {
    if (!g_flipOps) return false;
    int ready = 0;
    for (int i = 0; i < g_outputCount; ++i) if (g_outputs[i].spare) ++ready;
    return ready > 0;
}

// Какой кадр сейчас покажет карта, знаю не всегда: её могло заклинить посреди переворота.
// Поэтому при откате пишу в оба, и какой бы ни был на экране, он будет верным.
static void stopFlipping() {
    if (!g_flip) return;
    g_flip = false;
    for (int i = 0; i < g_outputCount; ++i) {
        OutputTarget& o = g_outputs[i];
        o.pending = o.touched = false;
        o.writeBoth = o.spare != nullptr;
    }
}

void setFlipEnabled(bool on) {
    if (!on) { stopFlipping(); return; }
    if (g_flip || !flipSupported()) return;
    for (int i = 0; i < g_outputCount; ++i) {
        OutputTarget& o = g_outputs[i];
        o.writeBoth = o.touched = o.pending = false;
        if (!o.spare) continue;
        // Сейчас на экране base, значит следующий кадр пишется в запасной.
        volatile u8* shown = o.base;
        o.base = o.spare;
        o.spare = shown;
        o.buffer ^= 1;
    }
    g_flip = true;
}

bool frameReady() {
    if (!g_flip) return true;
    u64 now = pit::ticks();
    bool ready = true;
    for (int i = 0; i < g_outputCount; ++i) {
        OutputTarget& o = g_outputs[i];
        if (!o.pending) continue;
        if (g_flipOps->done(o.head)) { o.pending = false; g_flipSeen = now; }
        else ready = false;
    }
    if (ready) return true;
    if (now - g_flipAt < FLIP_TIMEOUT_MS) return false;
    stopFlipping();
    return true;
}

void frameDone() {
    if (!g_flip) return;
    for (int i = 0; i < g_outputCount; ++i) {
        OutputTarget& o = g_outputs[i];
        if (!o.touched || !o.spare || !o.info.config.enabled) continue;
        o.touched = false;
        g_flipOps->flip(o.head, o.buffer);
        volatile u8* shown = o.base;
        o.base = o.spare;
        o.spare = shown;
        o.buffer ^= 1;
        o.pending = true;
        g_flipAt = pit::ticks();
    }
}

bool outputPoint(int i, int x, int y, int& headX, int& headY, int& head) {
    if (i < 0 || i >= g_outputCount) return false;
    const OutputTarget& o = g_outputs[i];
    const OutputConfig& c = o.info.config;
    if (o.head < 0 || !c.enabled || c.rotation || c.width < 1 || c.height < 1) return false;
    headX = (int)((i64)(x - c.x) * o.info.nativeWidth / c.width);
    headY = (int)((i64)(y - c.y) * o.info.nativeHeight / c.height);
    head = o.head;
    return true;
}

// Память тут не выделяю: сюда приходит и паника, а куча к этому моменту могла умереть.
static struct {
    bool on;
    OutputConfig config[MAX_OUTPUTS];
    OutputPixels area[MAX_OUTPUTS];
    u64 width, height;
    int scale, logicalW, logicalH;
} g_shared;

// Гасим оба буфера: после остановки переворота кадров неизвестно, какой из них на экране,
// и полосы по краям на втором мониторе оставались со старым рабочим столом.
static void blankOutput(const OutputTarget& o) {
    volatile u8* bufs[2] = { o.base, o.writeBoth ? o.spare : nullptr };
    for (volatile u8* b : bufs) {
        if (!b) continue;
        for (int y = 0; y < o.info.nativeHeight; ++y) {
            auto* row = reinterpret_cast<volatile u32*>(b + y * o.pitch);
            for (int x = 0; x < o.info.nativeWidth; ++x) row[x] = 0;
        }
    }
}

// Самый подробный экран задаёт размер картинки, холст обязан её вместить.
static bool sharedSize(u64& w, u64& h) {
    int on = 0;
    w = h = 0;
    for (int i = 0; i < g_outputCount; ++i) {
        const Output& o = g_outputs[i].info;
        if (!o.config.enabled) continue;
        ++on;
        u64 rw = o.config.rotation & 1 ? o.nativeHeight : o.nativeWidth;
        u64 rh = o.config.rotation & 1 ? o.nativeWidth : o.nativeHeight;
        if (rw * rh > w * h) { w = rw; h = rh; }
    }
    if (on < 2 || !w || !h) return false;
    if (w > g_fb.width) { h = h * g_fb.width / w; w = g_fb.width; }
    if (h > g_fb.height) { w = w * g_fb.height / h; h = g_fb.height; }
    return w && h;
}

// Заставка, прощание и паника рисуют один лист на весь буфер. На холсте из двух экранов лист
// растягивался через стык, а при разной плотности ещё и резался пополам. Теперь все выходы
// смотрят в один угол холста, каждый вписывает его со своими полями.
void beginSharedScreen() {
    u64 w, h;
    stopFlipping();
    // Плоскость с видео лежит выше кадра и закрыла бы панику.
    for (int i = 0; g_planeOps && i < g_outputCount; ++i) if (g_outputs[i].head >= 0) g_planeOps->hide(g_outputs[i].head);
    if (g_shared.on || !g_db || !g_layout || !sharedSize(w, h)) return;
    int scale = h >= 1800 ? 2 : 1;
    w -= w % scale; h -= h % scale;
    for (int i = 0; i < g_outputCount; ++i) {
        OutputTarget& o = g_outputs[i];
        g_shared.config[i] = o.info.config;
        g_shared.area[i] = o.area;
        if (!o.info.config.enabled) continue;
        o.info.config.x = o.info.config.y = 0;
        o.info.config.width = (int)w / scale;
        o.info.config.height = (int)h / scale;
        o.info.config.fit = 0;
        o.area = { 0, 0, scale };
        blankOutput(o);
    }
    g_shared.width = g_fb.width; g_shared.height = g_fb.height;
    g_shared.scale = g_scale;
    g_shared.logicalW = g_logicalW; g_shared.logicalH = g_logicalH;
    g_shared.on = true;
    g_fb.width = w; g_fb.height = h;
    g_scale = scale;
    g_logicalW = (int)w / scale; g_logicalH = (int)h / scale;
    resetClip();
    markDirtyAll();
}

void endSharedScreen() {
    if (!g_shared.on) return;
    g_shared.on = false;
    for (int i = 0; i < g_outputCount; ++i) {
        g_outputs[i].info.config = g_shared.config[i];
        g_outputs[i].area = g_shared.area[i];
        if (g_outputs[i].info.config.enabled) blankOutput(g_outputs[i]);
    }
    g_fb.width = g_shared.width; g_fb.height = g_shared.height;
    g_scale = g_shared.scale;
    g_logicalW = g_shared.logicalW; g_logicalH = g_shared.logicalH;
    resetClip();
    markDirtyAll();
}

bool outputPending() { return g_pendingOutput.ready || g_pendingPrimary.ready; }

void present() {
    if (!g_db || !g_dirty) return;
    presentArea(g_dx0, g_dy0, g_dx1, g_dy1);
    resetDirty();
}

void presentRect(u64 x, u64 y, u64 w, u64 h) {
    if (!g_db) return;
    u64 x1 = x + w, y1 = y + h;
    if (x1 > g_fb.width) x1 = g_fb.width;
    if (y1 > g_fb.height) y1 = g_fb.height;
    if (x >= x1 || y >= y1) return;
    presentArea(x, y, x1, y1);
}


// Логическая область экрана в пикселях заднего буфера.
struct Area { int x, y, w, h; };

// Смесь четырёх соседних точек. Значения t от 0 до 256, фиксированная точка: на
// 4K это восемь миллионов точек на кадр, делить тут нельзя.
static inline u32 mixPixels(u32 a, u32 b, u32 t) {
    u32 it = 256 - t;
    u32 rb = (((a & 0xFF00FFu) * it + (b & 0xFF00FFu) * t) >> 8) & 0xFF00FFu;
    u32 ga = ((a & 0x00FF00u) * it + (b & 0x00FF00u) * t) >> 8 & 0x00FF00u;
    return rb | ga;
}

struct Area;
static void presentHalved(const OutputTarget& o, const Area& a, int ox, int oy, u64 x0, u64 y0, u64 x1, u64 y1);

// Замер вывода по экранам для bench: путь и такты процессора.
static PresentStat g_stat[MAX_OUTPUTS];
static inline u64 tscNow() { u32 lo, hi; asm volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }
PresentStat presentStat(int i) { return i >= 0 && i < MAX_OUTPUTS ? g_stat[i] : PresentStat{}; }
void resetPresentStats() { for (PresentStat& s : g_stat) s = PresentStat{}; }

// Строка кадра через таблицы ночного света: кусками во временный буфер на стеке, потом
// кусок уходит в видеопамять целиком, а не по точке. Буфер раньше был один на всех, а
// полосы кадра выводят несколько ядер сразу: строки перемешивались, и с ночным светом
// по экрану шли жуткие полосы чужих кусков.
static constexpr int FILTER_CHUNK = 512;
static inline void filterChunk(const u32* src, u32* out, u64 n) {
    const ColorLut& t = *__atomic_load_n(&g_lut, __ATOMIC_ACQUIRE);
    for (u64 k = 0; k < n; ++k) {
        u32 c = src[k];
        out[k] = ((u32)t.r[(c >> 16) & 255] << 16) | ((u32)t.g[(c >> 8) & 255] << 8) | t.b[c & 255];
    }
}

static void presentOutputImpl(int i, const OutputTarget& o, u64 x0, u64 y0, u64 x1, u64 y1, u8& path);
static void presentScaled(int i, const OutputTarget& o, const Area& a, int vw, int vh, int ox, int oy,
                          u64 x0, u64 y0, u64 x1, u64 y1);
static void presentOutput(int i, const OutputTarget& o, u64 x0, u64 y0, u64 x1, u64 y1) {
    u64 t0 = tscNow();
    u8 path = PATH_NONE;
    presentOutputImpl(i, o, x0, y0, x1, y1, path);
    if (path == PATH_NONE) return;
    // Полосы одного кадра выводят несколько ядер сразу.
    __atomic_fetch_add(&g_stat[i].tsc, tscNow() - t0, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_stat[i].calls, 1u, __ATOMIC_RELAXED);
    g_stat[i].path = path;
}

static void presentOutputImpl(int i, const OutputTarget& o, u64 x0, u64 y0, u64 x1, u64 y1, u8& path) {
    const auto& c = o.info.config;
    const Area a{ o.area.x, o.area.y, c.width * o.area.k, c.height * o.area.k };
    if ((int)x1 <= a.x || (int)y1 <= a.y || (int)x0 >= a.x+a.w || (int)y0 >= a.y+a.h) return;
    int pw = o.info.nativeWidth, ph = o.info.nativeHeight;
    int rw = c.rotation & 1 ? ph : pw, rh = c.rotation & 1 ? pw : ph;
    int vw = rw, vh = rh;
    if (!c.fit) {
        if ((i64)rw*a.h > (i64)rh*a.w) vw = (int)((i64)rh*a.w/a.h);
        else vh = (int)((i64)rw*a.h/a.w);
    }
    if (vw < 1 || vh < 1) return;
    int ox = (rw-vw)/2, oy = (rh-vh)/2;
    // Родная ориентация и размер: обычный путь сводится к копированию строк.
    if (!c.rotation && vw == a.w && vh == a.h && o.r == 16 && o.g == 8 && o.b == 0) {
        int sx = (int)x0 > a.x ? (int)x0 : a.x, sy = (int)y0 > a.y ? (int)y0 : a.y;
        int ex = (int)x1 < a.x+a.w ? (int)x1 : a.x+a.w;
        int ey = (int)y1 < a.y+a.h ? (int)y1 : a.y+a.h;
        path = g_filter ? PATH_FILTER : PATH_ROWS;
        if (g_cardBlit && !g_filter && ex > sx && ey > sy &&
            g_cardBlit(o.base + (u64)(sy-a.y+oy)*o.pitch + (u64)(sx-a.x+ox)*4, (u32)o.pitch,
                       g_backPhys + (u64)sy*g_fb.pitch + (u64)sx*4, (u32)g_fb.pitch, (u32)(ex-sx)*4, (u32)(ey-sy))) {
            path = PATH_CARD;
            return;
        }
        for (int y = sy; y < ey; ++y) {
            const u32* src = reinterpret_cast<const u32*>(g_fb.base + y*g_fb.pitch) + sx;
            auto* dst = reinterpret_cast<volatile u32*>(o.base + (y-a.y+oy)*o.pitch) + sx-a.x+ox;
            if (g_filter) {
                u32 buf[FILTER_CHUNK];
                for (u64 done = 0, n = (u64)(ex - sx); done < n;) {
                    u64 k = n - done < (u64)FILTER_CHUNK ? n - done : (u64)FILTER_CHUNK;
                    filterChunk(src + done, buf, k);
                    if (g_rowCopy) g_rowCopy(dst + done, buf, k);
                    else for (u64 i = 0; i < k; ++i) dst[done + i] = buf[i];
                    done += k;
                }
                continue;
            }
            if (g_rowCopy) g_rowCopy(dst, src, (u64)(ex - sx));
            else for (int x = sx; x < ex; ++x) *dst++ = *src++;
        }
        return;
    }
    // Обычный случай с масштабом основного монитора 200%: холст вдвое подробнее этого экрана.
    if (!c.rotation && a.w == vw*2 && a.h == vh*2 && o.r == 16 && o.g == 8 && o.b == 0) {
        path = PATH_HALF;
        presentHalved(o, a, ox, oy, x0, y0, x1, y1);
        return;
    }
    // Дробный масштаб без поворота: по строкам через таблицу столбцов.
    if (!c.rotation && o.r == 16 && o.g == 8 && o.b == 0 && g_colTabOut[i] == vw && g_colTabSrc[i] == a.w) {
        path = PATH_SCALED;
        presentScaled(i, o, a, vw, vh, ox, oy, x0, y0, x1, y1);
        return;
    }
    path = PATH_SLOW;
    // Обходим только задетый прямоугольник с учётом поворота и всех масштабных копий.
    // Запас в одну точку: соседняя точка тоже попадает в смешивание.
    int lx0 = (int)x0 > a.x ? (int)x0-a.x-1 : 0, ly0 = (int)y0 > a.y ? (int)y0-a.y-1 : 0;
    int lx1 = (int)x1 < a.x+a.w ? (int)x1-a.x+1 : a.w;
    int ly1 = (int)y1 < a.y+a.h ? (int)y1-a.y+1 : a.h;
    if (lx0 < 0) lx0 = 0;
    if (ly0 < 0) ly0 = 0;
    if (lx1 > a.w) lx1 = a.w;
    if (ly1 > a.h) ly1 = a.h;
    int ux0 = (int)((i64)lx0*vw/a.w), uy0 = (int)((i64)ly0*vh/a.h);
    int ux1 = (int)(((i64)lx1*vw+a.w-1)/a.w), uy1 = (int)(((i64)ly1*vh+a.h-1)/a.h);
    i64 stepX = ((i64)a.w << 16) / vw, stepY = ((i64)a.h << 16) / vh;
    i64 maxX = (i64)(a.w-1) << 16, maxY = (i64)(a.h-1) << 16;
    for (int v = uy0; v < uy1; ++v) {
        i64 fy = v*stepY + stepY/2 - 32768;
        fy = fy < 0 ? 0 : fy > maxY ? maxY : fy;
        int sy = (int)(fy >> 16), sy1 = sy+1 < a.h ? sy+1 : sy;
        u32 ty = (u32)(fy >> 8) & 255;
        const u32* row0 = reinterpret_cast<const u32*>(g_fb.base + (a.y+sy)*g_fb.pitch) + a.x;
        const u32* row1 = reinterpret_cast<const u32*>(g_fb.base + (a.y+sy1)*g_fb.pitch) + a.x;
        for (int u = ux0; u < ux1; ++u) {
            i64 fx = u*stepX + stepX/2 - 32768;
            fx = fx < 0 ? 0 : fx > maxX ? maxX : fx;
            int sx = (int)(fx >> 16), sx1 = sx+1 < a.w ? sx+1 : sx;
            u32 tx = (u32)(fx >> 8) & 255;
            u32 pixel = mixPixels(mixPixels(row0[sx], row0[sx1], tx), mixPixels(row1[sx], row1[sx1], tx), ty);
            int ua = u+ox, vb = v+oy, dx = ua, dy = vb;
            if (c.rotation == 1) { dx = pw-1-vb; dy = ua; }
            else if (c.rotation == 2) { dx = pw-1-ua; dy = ph-1-vb; }
            else if (c.rotation == 3) { dx = vb; dy = ph-1-ua; }
            u32 r = (pixel>>16)&255, g = (pixel>>8)&255, blue = pixel&255;
            if (g_filter) { const ColorLut& t = *g_lut; r = t.r[r]; g = t.g[g]; blue = t.b[blue]; }
            reinterpret_cast<volatile u32*>(o.base + dy*o.pitch)[dx] = (r<<o.r)|(g<<o.g)|(blue<<o.b);
        }
    }
}

// Среднее четырёх точек без поэлементного смешивания: это в разы быстрее билинейного пути.
static inline u32 halfPixel(u32 p, u32 q, u32 r, u32 s) {
    constexpr u32 HIGH = 0xFCFCFC, LOW = 0x030303;
    u32 high = ((p & HIGH) >> 2) + ((q & HIGH) >> 2) + ((r & HIGH) >> 2) + ((s & HIGH) >> 2);
    u32 low = (((p & LOW) + (q & LOW) + (r & LOW) + (s & LOW)) >> 2) & LOW;
    return high + low;
}

static void presentHalved(const OutputTarget& o, const Area& a, int ox, int oy, u64 x0, u64 y0, u64 x1, u64 y1) {
    int sx0 = (int)x0 > a.x ? (int)x0 - a.x : 0, sy0 = (int)y0 > a.y ? (int)y0 - a.y : 0;
    int sx1 = (int)x1 < a.x + a.w ? (int)x1 - a.x : a.w, sy1 = (int)y1 < a.y + a.h ? (int)y1 - a.y : a.h;
    int ux0 = sx0 / 2, ux1 = (sx1 + 1) / 2, vy0 = sy0 / 2, vy1 = (sy1 + 1) / 2;
    for (int v = vy0; v < vy1; ++v) {
        const u32* row0 = reinterpret_cast<const u32*>(g_fb.base + (a.y + v*2)*g_fb.pitch) + a.x;
        const u32* row1 = reinterpret_cast<const u32*>(g_fb.base + (a.y + v*2 + 1)*g_fb.pitch) + a.x;
        auto* dst = reinterpret_cast<volatile u32*>(o.base + (v + oy)*o.pitch) + ox;
        // С ночным светом раньше уходили на билинейный путь по точке: второй монитор
        // на 200% от этого еле ворочался. Половиним кусок на стеке и красим его там.
        if (g_filter) {
            u32 half[FILTER_CHUNK], warm[FILTER_CHUNK];
            for (int u = ux0; u < ux1;) {
                int k = ux1 - u < FILTER_CHUNK ? ux1 - u : FILTER_CHUNK;
                if (g_rowHalve) g_rowHalve(half, row0 + u*2, row1 + u*2, (u64)k);
                else for (int i = 0; i < k; ++i) half[i] = halfPixel(row0[(u+i)*2], row0[(u+i)*2+1], row1[(u+i)*2], row1[(u+i)*2+1]);
                filterChunk(half, warm, (u64)k);
                if (g_rowCopy) g_rowCopy(dst + u, warm, (u64)k);
                else for (int i = 0; i < k; ++i) dst[u + i] = warm[i];
                u += k;
            }
            continue;
        }
        if (g_rowHalve) { g_rowHalve(dst + ux0, row0 + ux0*2, row1 + ux0*2, (u64)(ux1 - ux0)); continue; }
        for (int u = ux0; u < ux1; ++u) dst[u] = halfPixel(row0[u*2], row0[u*2+1], row1[u*2], row1[u*2+1]);
    }
}

// Строка экрана собирается кусками на стеке: смешать две строки холста (SSE2), пройти по
// таблице столбцов, покрасить ночным светом и отдать в видеопамять целым куском.
static void presentScaled(int i, const OutputTarget& o, const Area& a, int vw, int vh, int ox, int oy,
                          u64 x0, u64 y0, u64 x1, u64 y1) {
    constexpr int OUT_CHUNK = 512, SRC_CAP = 1536;
    // Задетый прямоугольник холста в столбцы и строки экрана, с запасом в точку на смешивание.
    int lx0 = (int)x0 > a.x ? (int)x0 - a.x - 1 : 0, ly0 = (int)y0 > a.y ? (int)y0 - a.y - 1 : 0;
    int lx1 = (int)x1 < a.x + a.w ? (int)x1 - a.x + 1 : a.w, ly1 = (int)y1 < a.y + a.h ? (int)y1 - a.y + 1 : a.h;
    if (lx0 < 0) lx0 = 0;
    if (ly0 < 0) ly0 = 0;
    if (lx1 > a.w) lx1 = a.w;
    if (ly1 > a.h) ly1 = a.h;
    int ux0 = (int)((i64)lx0 * vw / a.w), uy0 = (int)((i64)ly0 * vh / a.h);
    int ux1 = (int)(((i64)lx1 * vw + a.w - 1) / a.w), uy1 = (int)(((i64)ly1 * vh + a.h - 1) / a.h);
    if (ux1 > vw) ux1 = vw;
    if (uy1 > vh) uy1 = vh;
    // Сколько столбцов экрана за раз, чтобы их точки холста влезли в буфер смешивания.
    int chunk = (int)((i64)(SRC_CAP - 4) * vw / a.w);
    if (chunk > OUT_CHUNK) chunk = OUT_CHUNK;
    if (chunk < 1) chunk = 1;
    const u32* tab = g_colTab[i];
    u32 mixed[SRC_CAP], out[OUT_CHUNK], warm[OUT_CHUNK];
    for (int v = uy0; v < uy1; ++v) {
        int sy; u32 ty;
        scale::rowOf(v, vh, a.h, sy, ty);
        const u32* row0 = reinterpret_cast<const u32*>(g_fb.base + (a.y + sy) * g_fb.pitch) + a.x;
        const u32* row1 = ty ? row0 + g_fb.pitch / 4 : row0;
        auto* dst = reinterpret_cast<volatile u32*>(o.base + (v + oy) * o.pitch) + ox;
        for (int u = ux0; u < ux1; u += chunk) {
            int k = ux1 - u < chunk ? ux1 - u : chunk;
            if (g_scaleChunk) g_scaleChunk(out, row0, row1, ty, tab + u, k, mixed);
            else scale::scaleChunkScalar(out, row0, row1, ty, tab + u, k);
            const u32* ready = out;
            if (g_filter) { filterChunk(out, warm, (u64)k); ready = warm; }
            if (g_rowCopy) g_rowCopy(dst + u, ready, (u64)k);
            else for (int j = 0; j < k; ++j) dst[u + j] = ready[j];
        }
    }
}

static void presentArea(u64 x0, u64 y0, u64 x1, u64 y1) {
    if (g_layout) {
        for (int i = 0; i < g_outputCount; ++i) {
            OutputTarget& o = g_outputs[i];
            if (!o.info.config.enabled) continue;
            presentOutput(i, o, x0, y0, x1, y1);
            const Area a{ o.area.x, o.area.y, o.info.config.width * o.area.k, o.info.config.height * o.area.k };
            if ((int)x1 > a.x && (int)y1 > a.y && (int)x0 < a.x + a.w && (int)y0 < a.y + a.h) o.touched = true;
            if (!o.writeBoth) continue;
            OutputTarget other = o;
            other.base = o.spare;
            presentOutput(i, other, x0, y0, x1, y1);
        }
        return;
    }
    const u64 n = x1 - x0;
    if (g_swizzle || g_filter) {
        const ColorLut& lut = *__atomic_load_n(&g_lut, __ATOMIC_ACQUIRE);
        for (u64 y = y0; y < y1 && y < g_hwH; ++y) {
            const u32* src = reinterpret_cast<const u32*>(g_fb.base + y * g_fb.pitch) + x0;
            volatile u32* dst = reinterpret_cast<volatile u32*>(g_hw + y * g_hwPitch) + x0;
            for (u64 k = 0; k < n; ++k) {
                u32 c = src[k];
                dst[k] = g_filter
                    ? ((u32)lut.r[(c >> 16) & 255] << g_hwR) | ((u32)lut.g[(c >> 8) & 255] << g_hwG) | ((u32)lut.b[c & 255] << g_hwB)
                    : (((c >> 16) & 255) << g_hwR) | (((c >> 8) & 255) << g_hwG) | ((c & 255) << g_hwB);
            }
        }
        return;
    }

    for (u64 y = y0; y < y1 && y < g_hwH; ++y) {
        const u32* src = reinterpret_cast<const u32*>(g_fb.base + y * g_fb.pitch) + x0;
        volatile u32* dst = reinterpret_cast<volatile u32*>(g_hw + y * g_hwPitch) + x0;
        if ((((u64)dst | (u64)src) & 7) == 0) {
            u64 pairs = n / 2;
            asm volatile("cld; rep movsq"
                         : "+D"(dst), "+S"(src), "+c"(pairs)
                         :
                         : "memory");
            if (n & 1) reinterpret_cast<volatile u32*>(dst)[0] = *src;
        } else {
            for (u64 k = 0; k < n; ++k) dst[k] = src[k];
        }
    }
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
    if (((u64)p & 7) && n) { p[0] = color; i = 1; }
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

u32 isqrt(u32 n) {
    if (n == 0) return 0;
    u32 x = n, y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + n / x) / 2; }
    return x;
}
}

u32 blendPacked(u32 srcPacked, u32 dstPacked, u8 alpha, u8 rShift, u8 gShift, u8 bShift) {
    if (alpha == 0) return dstPacked;
    if (alpha == 255) return srcPacked;
    auto ch = [&](u8 shift) -> u8 {
        u8 s = (srcPacked >> shift) & 0xFF;
        u8 d = (dstPacked >> shift) & 0xFF;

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

void fillRoundedRect(u64 x, u64 y, u64 w, u64 h, u32 radius, u32 colorPacked, u8 corners) {
    if (!g_ready || w == 0 || h == 0) return;
    u64 maxR = (w < h ? w : h) / 2;
    u64 r = radius > maxR ? maxR : radius;
    if (r == 0) { fillRect(x, y, w, h, colorPacked); return; }

    if (h > 2 * r) fillRect(x, y + r, w, h - 2 * r, colorPacked);
    if (w > 2 * r) fillRect(x + r, y, w - 2 * r, r, colorPacked);
    if (w > 2 * r) fillRect(x + r, y + h - r, w - 2 * r, r, colorPacked);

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
            }
        }
    }
}

void drawSoftShadow(u64 x, u64 y, u64 w, u64 h, u32 radius, u8 baseAlpha, int layers) {
    if (!g_ready || layers <= 0 || w == 0 || h == 0) return;
    (void)radius;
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
        strip((i64)x + (i64)w, (i64)y + off, off, (i64)h, a);
        strip((i64)x + off, (i64)y + (i64)h, (i64)w, off, a);
    }
}
}
