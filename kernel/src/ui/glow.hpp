// ЫвакОС - мягкое пятно света для фонов "жидкого стекла" (обои Доски, меню режимов).
// Раньше рисовал стопкой кругов, и по краям шли кольца. Тут спад гладкий, по точкам:
// сила (1 - d^2/r^2)^2, считается в целых. Только для непрозрачной поверхности.
#pragma once
#include "core.hpp"

namespace yvak::ui {
inline void glow(Surface& s, int cx, int cy, int r, u32 rgbHex, u32 alpha) {
    if (r <= 0 || !s.px) return;
    u32 cr = (rgbHex >> 16) & 0xFF, cg = (rgbHex >> 8) & 0xFF, cb = rgbHex & 0xFF;
    int y0 = cy - r < 0 ? 0 : cy - r, y1 = cy + r > s.h ? s.h : cy + r;
    int x0 = cx - r < 0 ? 0 : cx - r, x1 = cx + r > s.w ? s.w : cx + r;
    i64 rr = (i64)r * r;
    for (int y = y0; y < y1; ++y) {
        u32* row = s.row(y);
        i64 dy = y - cy;
        for (int x = x0; x < x1; ++x) {
            i64 dx = x - cx, d = dx * dx + dy * dy;
            if (d >= rr) continue;
            u32 k = (u32)(256 - d * 256 / rr);          // 0..256
            u32 a = alpha * (k * k >> 8) >> 8;          // 0..alpha
            if (!a) continue;
            u32 p = row[x];
            u32 pr = (p >> 16) & 0xFF, pg = (p >> 8) & 0xFF, pb = p & 0xFF;
            pr += (cr - pr) * a / 255; pg += (cg - pg) * a / 255; pb += (cb - pb) * a / 255;
            row[x] = 0xFF000000u | (pr << 16) | (pg << 8) | pb;
        }
    }
}
}
