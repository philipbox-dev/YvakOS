// ЫвакОС - процессорный бэкенд кадра (см. backend_cpu.hpp). Быстрые пути: строки
// непрозрачных окон копируются целиком, смешивание идёт на SSE2 (blit.hpp), а точка за
// точкой считаются только углы, тени в углах и окна в полупрозрачной анимации.
#include "backend_cpu.hpp"
#include "blit.hpp"
#include "liquid.hpp"
#include "closefx.hpp"

namespace yvak::ui::cpu {
namespace {
constexpr int MAX_R = LAYER_MAX_RADIUS;
u8 g_corner[MAX_R + 1][MAX_R][MAX_R];
bool g_cornerReady[MAX_R + 1];

inline u32 lerpPx(u32 a, u32 b, u32 t) {
    u32 it = 256 - t;
    u32 rb = (((a & 0xFF00FFu) * it + (b & 0xFF00FFu) * t) >> 8) & 0xFF00FFu;
    u32 ag = (((a >> 8) & 0xFF00FFu) * it + ((b >> 8) & 0xFF00FFu) * t) & 0xFF00FF00u;
    return rb | ag;
}

void wall(const LayerTarget& t, const Layer& l) {
    Rect px = l.clip;
    for (int y = px.y; y < px.bottom(); ++y) {
        u32* row = t.back.row(y) + px.x;
        if (t.hasWall) { __builtin_memcpy(row, t.wall.row(y) + px.x, (u64)px.w * 4); continue; }
        for (int x = 0; x < px.w; ++x) row[x] = l.color;
    }
}

// Тень одного цвета: середина идёт заливкой строки, а сглаживание нужно только в углах.
void shadow(const LayerTarget& t, const Layer& l) {
    Rect sh = l.frame, v = l.clip;
    int rad = l.radius;
    u32 color = l.color;
    const u8* ct = cornerTable(rad);
    for (int y = v.y; y < v.bottom(); ++y) {
        int sy = y - sh.y, cy = sy < rad ? sy : sh.h - 1 - sy;
        int left = v.x, right = v.right();
        u32* dst = t.back.row(y);
        if (ct && (sy < rad || sy >= sh.h - rad)) {
            int cornerEnd = imin(right, sh.x + rad), cornerStart = imax(left, sh.right() - rad);
            auto corner = [&](int from, int to) {
                for (int x = from; x < to; ++x) {
                    int sx = x - sh.x;
                    u32 cov = ct[cy * MAX_R + (sx < rad ? sx : sh.w - 1 - sx)];
                    if (cov) dst[x] = over(dst[x] | blit::OPAQUE, scalePx(color, cov + (cov >> 7))) | blit::OPAQUE;
                }
            };
            corner(left, cornerEnd);
            corner(cornerStart, right);
            left = imax(left, cornerEnd);
            right = imin(right, cornerStart);
        }
        if (left < right) blit::blendSolid(dst + left, color, right - left);
    }
}

// Медленный путь с полной формулой: углы и окна в полупрозрачной анимации.
void span(const LayerTarget& t, const Layer& l, int y, int x0, int x1, const u8* ct, const u32* mrow) {
    Rect fr = l.frame;
    int rad = l.radius;
    u32 op = l.opacity;
    int sy = y - fr.y, cy = sy < rad ? sy : fr.h - 1 - sy;
    bool cornerRow = ct && (sy < rad || sy >= fr.h - rad);
    const u32* src = l.surf->row(sy);
    u32* dst = t.back.row(y);
    for (int x = x0; x < x1; ++x) {
        int sx = x - fr.x;
        u32 s = src[sx];
        if (!s) continue;
        u32 cov = 255;
        if (cornerRow) {
            if (sx < rad) cov = ct[cy * MAX_R + sx];
            else if (sx >= fr.w - rad) cov = ct[cy * MAX_R + (fr.w - 1 - sx)];
            if (!cov) continue;
        }
        u32 out = (s >> 24) == 255 ? s : mrow ? over(mrow[x] | blit::OPAQUE, s) : over(dst[x] | blit::OPAQUE, s);
        u32 k = cov * op;
        if (k < 255 * 255) {
            k = (k + 127) / 255;
            out = lerpPx(dst[x], out, k + (k >> 7));
        }
        dst[x] = out | blit::OPAQUE;
    }
}

// Стекло: точка фона считается из куска под окном, поверх ложится поверхность окна.
void glass(const LayerTarget& t, const Layer& l) {
    Rect fr = l.frame, v = l.clip;
    int rad = l.radius;
    u32 op = l.opacity;
    const u8* ct = cornerTable(rad);
    for (int y = v.y; y < v.bottom(); ++y) {
        int sy = y - fr.y, cy = sy < rad ? sy : fr.h - 1 - sy;
        if (sy < 0 || sy >= l.surf->h) continue;
        bool cornerRow = ct && (sy < rad || sy >= fr.h - rad);
        const u32* src = l.surf->row(sy);
        u32* dst = t.back.row(y);
        for (int x = v.x; x < v.right(); ++x) {
            int sx = x - fr.x;
            u32 cov = 255;
            if (cornerRow) {
                if (sx < rad) cov = ct[cy * MAX_R + sx];
                else if (sx >= fr.w - rad) cov = ct[cy * MAX_R + (fr.w - 1 - sx)];
                if (!cov) continue;
            }
            u32 s = src[sx];
            u32 out = (s >> 24) == 255 ? s : over(liquid::shade(*l.pane, *l.look, fr, rad, t.k, x, y), s);
            u32 k = cov * op;
            if (k < 255 * 255) {
                k = (k + 127) / 255;
                out = lerpPx(dst[x], out, k + (k >> 7));
            }
            dst[x] = out | blit::OPAQUE;
        }
    }
}

// Мягкая тень. Размытый прямоугольник раскладывается на произведение двух полос, поэтому
// середина строки - обычная заливка, а поточечно идут только края.
u32 fall(int d, int size, int soft) {
    // d от -soft (снаружи) до size + soft: нарастает у одного края и спадает у другого.
    int e = imin(d, size - 1 - d) + soft;
    if (e <= 0) return 0;
    if (e >= 2 * soft) return 256;
    u32 t = (u32)(e * 256 / (2 * soft));
    return t * t * (768 - 2 * t) >> 16;
}

void softShadow(const LayerTarget& t, const Layer& l) {
    Rect f = l.frame, v = l.clip;
    int s = l.soft;
    for (int y = v.y; y < v.bottom(); ++y) {
        u32 ky = fall(y - f.y, f.h, s);
        if (!ky) continue;
        u32* dst = t.back.row(y);
        auto pixels = [&](int from, int to) {
            for (int x = from; x < to; ++x) {
                u32 k = fall(x - f.x, f.w, s) * ky >> 8;
                if (k) dst[x] = over(dst[x] | blit::OPAQUE, scalePx(l.color, k)) | blit::OPAQUE;
            }
        };
        auto run = [&](int from, int to) {
            int a = iclamp(f.x + s, from, to), b = iclamp(f.right() - s, a, to);
            pixels(from, a);
            if (a < b) blit::blendSolid(dst + a, scalePx(l.color, ky), b - a);
            pixels(b, to);
        };
        if (y >= l.hole.y && y < l.hole.bottom() && l.hole.w > 0) {
            run(v.x, iclamp(l.hole.x, v.x, v.right()));
            run(iclamp(l.hole.right(), v.x, v.right()), v.right());
        } else run(v.x, v.right());
    }
}

// Окно живёт в плотности своего монитора, а на соседний только заезжает: там без углов
// и ближайшей точкой. Это кадры перетаскивания, ради них быстрый путь не усложняем.
void foreign(const LayerTarget& t, const Layer& l) {
    const Surface& s = *l.surf;
    Rect fr = l.frame, v = l.clip;
    int ws = s.scale;
    bool mica = l.material && t.hasMica;
    u32 op = l.opacity;
    for (int y = v.y; y < v.bottom(); ++y) {
        int sy = (y - fr.y) * ws / t.k;
        if (sy < 0 || sy >= s.h) continue;
        const u32* src = s.row(sy);
        u32* dst = t.back.row(y);
        const u32* mrow = mica ? t.mica.row(y) : nullptr;
        for (int x = v.x; x < v.right(); ++x) {
            int sx = (x - fr.x) * ws / t.k;
            if (sx < 0 || sx >= s.w || !src[sx]) continue;
            u32 p = src[sx];
            u32 out = (p >> 24) == 255 ? p : over((mrow ? mrow[x] : dst[x]) | blit::OPAQUE, p);
            if (op != 255) out = lerpPx(dst[x], out, op + (op >> 7));
            dst[x] = out | blit::OPAQUE;
        }
    }
}

void window(const LayerTarget& t, const Layer& l) {
    if (l.surf->scale != t.k) { foreign(t, l); return; }
    if (l.pane) { glass(t, l); return; }
    Rect fr = l.frame, v = l.clip;
    int rad = l.radius;
    const u8* ct = cornerTable(rad);
    bool mica = l.material && t.hasMica;
    for (int y = v.y; y < v.bottom(); ++y) {
        int sy = y - fr.y;
        if (sy < 0 || sy >= l.surf->h) continue;
        const u32* mrow = mica ? t.mica.row(y) : nullptr;
        if (l.opacity != 255) { span(t, l, y, v.x, v.right(), ct, mrow); continue; }
        int left = v.x, right = v.right();
        if (ct && (sy < rad || sy >= fr.h - rad)) {
            int cornerEnd = imin(right, fr.x + rad), cornerStart = imax(left, fr.right() - rad);
            span(t, l, y, left, cornerEnd, ct, mrow);
            span(t, l, y, cornerStart, right, ct, mrow);
            left = imax(left, cornerEnd);
            right = imin(right, cornerStart);
        }
        if (left >= right) continue;
        const u32* src = l.surf->row(sy) + (left - fr.x);
        u32* dst = t.back.row(y) + left;
        if (l.opaque) __builtin_memcpy(dst, src, (u64)(right - left) * 4);
        else if (mica) blit::blendRowOn(dst, src, mrow + left, right - left);
        else blit::blendRow(dst, src, right - left);
    }
}

// Окно в лампе или приближении: каждая строка экрана берёт свою строку окна и растягивает
// её ближайшей точкой между краями из таблицы. Без углов и материала: это доли секунды.
void warp(const LayerTarget& t, const Layer& l) {
    const Warp& wp = *l.warp;
    const Surface& s = *l.surf;
    Rect v = l.clip;
    int k = t.k, ws = s.scale;
    u32 op = l.opacity;
    for (int y = v.y; y < v.bottom(); ++y) {
        int ly = y / k + t.logical.y - wp.bounds.y;
        if (ly < 0 || ly >= wp.count) continue;
        const WarpRow& row = wp.rows[ly];
        if (row.src < 0) continue;
        int sy = row.src * ws + (y % k) * ws / k;
        if (sy >= s.h) continue;
        int px0 = (row.x0 - t.logical.x) * k, px1 = (row.x1 - t.logical.x) * k, spanW = px1 - px0;
        if (spanW <= 0) continue;
        int from = imax(v.x, px0), to = imin(v.right(), px1);
        const u32* src = s.row(sy);
        u32* dst = t.back.row(y);
        for (int x = from; x < to; ++x) {
            int sx = (int)((i64)(x - px0) * s.w / spanW);
            u32 p = src[sx];
            if (!p) continue;
            u32 out = (p >> 24) == 255 ? p : over(dst[x] | blit::OPAQUE, p);
            if (op != 255) out = lerpPx(dst[x], out, op + (op >> 7));
            dst[x] = out | blit::OPAQUE;
        }
    }
}

// Эффект закрытия рисует сам: осколки, капли, огонь. Окно живёт в своей плотности.
void effect(const LayerTarget& t, const Layer& l) {
    const Surface& s = *l.surf;
    closefx::Target ft;
    ft.dst = t.back.px; ft.dstStride = t.back.stride;
    ft.clip = l.clip;
    ft.ox = (float)l.frame.x; ft.oy = (float)l.frame.y; ft.k = (float)t.k;
    ft.src = s.px; ft.srcStride = s.stride; ft.srcW = s.w; ft.srcH = s.h; ft.srcK = (float)s.scale;
    closefx::render(*l.fx, l.fxTime, ft);
}
}

const u8* cornerTable(int r) {
    if (r <= 0 || r > MAX_R) return nullptr;
    if (!g_cornerReady[r]) {
        for (int y = 0; y < r; ++y)
            for (int x = 0; x < r; ++x) {
                float dx = r - (x + 0.5f), dy = r - (y + 0.5f);
                float d = sqrtf_(dx * dx + dy * dy) - r;
                float c = fclamp(0.5f - d, 0, 1);
                g_corner[r][y][x] = (u8)(c * 255 + 0.5f);
            }
        g_cornerReady[r] = true;
    }
    return &g_corner[r][0][0];
}

void run(const LayerTarget& t, const Layer* layers, int count) {
    for (int i = 0; i < count; ++i) {
        const Layer& l = layers[i];
        switch (l.kind) {
        case LAYER_WALL: wall(t, l); break;
        case LAYER_SHADOW: if (l.soft > 0) softShadow(t, l); else shadow(t, l); break;
        case LAYER_WINDOW: window(t, l); break;
        case LAYER_WARP: warp(t, l); break;
        case LAYER_FX: effect(t, l); break;
        }
    }
}
}
