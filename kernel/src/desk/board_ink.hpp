// ЫвакОС - чернила Доски: ровный штрих любой толщины. Каждый кусок штриха - капсула
// (отрезок со скруглёнными концами); покрытие пикселя берётся как максимум по всем
// капсулам штриха, поэтому на стыках край не темнеет и не идёт бусинами. Через точки
// ввода идёт гладкая кривая: квадратичные дуги между серединами соседних отрезков.
// Проверяет test_board_ink на хосте.
#pragma once
#include "../types.h"

namespace yvak::desk::ink {
struct P2 { float x, y; };

// Куда рисовать: пиксели (непрозрачные, ARGB), маска покрытия того же размера и
// прямоугольник, за который выходить нельзя (в пикселях, правая и нижняя не включены).
struct Target {
    u32* px = nullptr;
    int stride = 0;
    u8* mask = nullptr;
    int mstride = 0;
    int cx0 = 0, cy0 = 0, cx1 = 0, cy1 = 0;
};

inline float fmin2(float a, float b) { return a < b ? a : b; }
inline float fmax2(float a, float b) { return a > b ? a : b; }

// Цвет c поверх d с непрозрачностью a (0..255).
inline u32 blend(u32 d, u32 c, u32 a) {
    u32 out = 0xFF000000u;
    for (int sh = 0; sh < 24; sh += 8) {
        int x = (int)((d >> sh) & 0xFF), y = (int)((c >> sh) & 0xFF);
        int v = x + ((y - x) * (int)a + (y > x ? 127 : -127)) / 255;
        out |= (u32)(v < 0 ? 0 : v > 255 ? 255 : v) << sh;
    }
    return out;
}

// Капсула радиуса r. В маске копится наибольшее покрытие; пиксель докрашивается
// ровно настолько, насколько покрытие выросло, так что повторный проход не темнит.
inline void capsule(Target& t, P2 a, P2 b, float r, u32 color) {
    if (r < 0.5f) r = 0.5f;
    float ro = r + 0.5f, ri = r - 0.5f;
    int x0 = (int)(fmin2(a.x, b.x) - ro) - 1, x1 = (int)(fmax2(a.x, b.x) + ro) + 2;
    int y0 = (int)(fmin2(a.y, b.y) - ro) - 1, y1 = (int)(fmax2(a.y, b.y) + ro) + 2;
    if (x0 < t.cx0) x0 = t.cx0;
    if (y0 < t.cy0) y0 = t.cy0;
    if (x1 > t.cx1) x1 = t.cx1;
    if (y1 > t.cy1) y1 = t.cy1;
    if (x0 >= x1 || y0 >= y1) return;
    float vx = b.x - a.x, vy = b.y - a.y, l2 = vx * vx + vy * vy;
    float inv = l2 > 1e-6f ? 1.f / l2 : 0.f;
    float ro2 = ro * ro, ri2 = ri > 0 ? ri * ri : -1.f;
    for (int y = y0; y < y1; ++y) {
        u32* row = t.px + (i64)y * t.stride;
        u8* mrow = t.mask + (i64)y * t.mstride;
        float wy = (float)y + 0.5f - a.y;
        for (int x = x0; x < x1; ++x) {
            float wx = (float)x + 0.5f - a.x;
            float k = (wx * vx + wy * vy) * inv;
            k = k < 0 ? 0 : k > 1 ? 1 : k;
            float dx = wx - vx * k, dy = wy - vy * k, d2 = dx * dx + dy * dy;
            if (d2 >= ro2) continue;
            u32 cov = d2 <= ri2 ? 255u : (u32)((ro - __builtin_sqrtf(d2)) * 255.f + 0.5f);
            if (cov > 255) cov = 255;
            u32 old = mrow[x];
            if (cov <= old) continue;
            mrow[x] = (u8)cov;
            u32 al = old ? (cov - old) * 255 / (255 - old) : cov;
            row[x] = al >= 255 ? (color | 0xFF000000u) : blend(row[x], color, al);
        }
    }
}

inline P2 mid(P2 a, P2 b) { return P2{ (a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f }; }

// Квадратичная дуга a -> b с управляющей точкой c, мелкими отрезками в cap(from, to).
template <class Cap> void quad(P2 a, P2 c, P2 b, Cap&& cap) {
    float dx1 = c.x - a.x, dy1 = c.y - a.y, dx2 = b.x - c.x, dy2 = b.y - c.y;
    float len = __builtin_sqrtf(dx1 * dx1 + dy1 * dy1) + __builtin_sqrtf(dx2 * dx2 + dy2 * dy2);
    int n = (int)(len / 3.f) + 1;
    if (n > 48) n = 48;
    P2 prev = a;
    for (int i = 1; i <= n; ++i) {
        float s = (float)i / (float)n, u = 1 - s;
        P2 q{ u * u * a.x + 2 * u * s * c.x + s * s * b.x, u * u * a.y + 2 * u * s * c.y + s * s * b.y };
        cap(prev, q);
        prev = q;
    }
}

// Штрих по точкам pt(0..n-1) рисуется кусками, чтобы его можно было вести на ходу:
// piece(j) - кусок, который становится известен, когда пришла точка j (j >= 1);
// tail - последний кусок до самой последней точки. Весь штрих = dot (если точка одна)
// или piece(1..n-1) + tail.
template <class Pt, class Cap> void piece(Pt&& pt, int j, Cap&& cap) {
    if (j == 1) { P2 a = pt(0), b = pt(1); cap(a, mid(a, b)); return; }
    P2 p0 = pt(j - 2), p1 = pt(j - 1), p2 = pt(j);
    quad(mid(p0, p1), p1, mid(p1, p2), cap);
}
template <class Pt, class Cap> void tail(Pt&& pt, int n, Cap&& cap) {
    if (n < 2) { P2 a = pt(0); cap(a, a); return; }
    P2 a = pt(n - 2), b = pt(n - 1);
    cap(mid(a, b), b);
}
template <class Pt, class Cap> void whole(Pt&& pt, int n, Cap&& cap) {
    for (int j = 1; j < n; ++j) piece(pt, j, cap);
    tail(pt, n, cap);
}
}
