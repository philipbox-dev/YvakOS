// ЫвакОС - размытие картинки: три прохода скользящего среднего по строкам и по столбцам,
// что на глаз почти гаусс. Для фона экрана входа: считается один раз, не каждый кадр.
// Чистая функция, проверяется tests/test_boxblur.cpp.
#pragma once
#include "core.hpp"

namespace yvak::ui::boxblur {
namespace detail {
// Один проход по n точкам с шагом step. tmp - копия ряда на n точек.
inline void pass(u32* p, int n, int step, int r, u32* tmp) {
    if (n <= 1 || r <= 0) return;
    for (int i = 0; i < n; ++i) tmp[i] = p[(i64)i * step];
    u32 sum[4] = {};
    auto add = [&](u32 v, int sign) {
        for (int c = 0; c < 4; ++c) sum[c] += (u32)((int)((v >> (8 * c)) & 255) * sign);
    };
    // Края продлеваются крайней точкой: тёмной рамки по краю экрана не будет.
    auto at = [&](int i) { return tmp[i < 0 ? 0 : i >= n ? n - 1 : i]; };
    for (int i = -r; i <= r; ++i) add(at(i), 1);
    u32 win = (u32)(2 * r + 1);
    for (int i = 0; i < n; ++i) {
        u32 v = 0;
        for (int c = 0; c < 4; ++c) v |= ((sum[c] + win / 2) / win & 255) << (8 * c);
        p[(i64)i * step] = v;
        add(at(i + r + 1), 1);
        add(at(i - r), -1);
    }
}
}

// Размыть s с радиусом r пикселей. tmp - рабочий буфер на max(w, h) точек.
inline void blur(Surface& s, int r, u32* tmp) {
    if (!s.px || r <= 0 || !tmp) return;
    int r3 = imax(1, r / 2);
    for (int k = 0; k < 3; ++k) {
        for (int y = 0; y < s.h; ++y) detail::pass(s.row(y), s.w, 1, r3, tmp);
        for (int x = 0; x < s.w; ++x) detail::pass(s.px + x, s.h, s.stride, r3, tmp);
    }
}
}
