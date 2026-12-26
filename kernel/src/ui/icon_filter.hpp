// ЫвакОС - наборы значков из одних и тех же плиток: монохром в цвет темы, серые, круглые.
// Плитка приложения пропускается через фильтр один раз и дальше берётся из кеша (icons.cpp).
// Точки премультиплицированные ARGB. Проверяется tests/test_icon_filter.cpp.
#pragma once
#include "core.hpp"

namespace yvak::ui::iconfilter {
enum Kind { NONE, MONO, GRAY, ROUND, COUNT };

namespace detail {
inline u32 ch(u32 p, int sh) { return (p >> sh) & 255; }
inline u32 pack(u32 a, u32 r, u32 g, u32 b) { return a << 24 | r << 16 | g << 8 | b; }
// Яркость премультиплицированной точки, тоже премультиплицированная (0..a).
inline u32 luma(u32 p) { return (ch(p, 16) * 3 + ch(p, 8) * 6 + ch(p, 0) + 5) / 10; }
}

// dark, light - концы монохрома (тёмные места плитки и светлые), без прозрачности.
inline void apply(int kind, const u32* src, u32* dst, int w, int h, u32 dark, u32 light) {
    using namespace detail;
    float cx = (w - 1) / 2.0f, cy = (h - 1) / 2.0f, rad = (w < h ? w : h) / 2.0f;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            u32 p = src[y * w + x], a = p >> 24;
            u32 out = p;
            if (kind == GRAY) {
                u32 l = luma(p);
                out = pack(a, l, l, l);
            } else if (kind == MONO && a) {
                u32 t = luma(p) * 255 / a;                     // 0..255 без учёта прозрачности
                auto mixc = [&](int sh) { u32 v = (ch(dark, sh) * (255 - t) + ch(light, sh) * t) / 255; return (v * a + 127) / 255; };
                out = pack(a, mixc(16), mixc(8), mixc(0));
            } else if (kind == ROUND) {
                float dx = x - cx, dy = y - cy;
                float cov = rad - sqrtf_(dx * dx + dy * dy) + 0.5f;
                if (cov <= 0) out = 0;
                else if (cov < 1) out = scalePx(p, (u32)(cov * 256));
            }
            dst[y * w + x] = out;
        }
}
}
