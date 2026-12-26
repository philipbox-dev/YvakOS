// ЫвакОС - политика оконного менеджера: как расставлять обычные окна на рабочей области.
// Плавающая ничего не трогает (окна стоят, где их поставили). Остальные раскладывают все
// обычные окна монитора без промежутков между ними и экраном, кроме зазора gap:
//   плитка  - главное окно слева, остальные стопкой справа (как dwm и i3 в режиме tiling);
//   монокль - каждое окно на всю область, видно верхнее;
//   сетка   - ровная сетка, последняя строка растянута.
// Здесь только геометрия, без окон и памяти: так её проверяет тест на хосте (test_wmpolicy).
#pragma once
#include "core.hpp"

namespace yvak::ui::wmpolicy {
enum Kind : u8 { FLOAT, TILE, MONOCLE, GRID, KIND_COUNT };

struct Params {
    int gap = 8;               // зазор между окнами и до края области, в точках
    int masterPermille = 550;  // доля главного столбца в плитке, 200..800
    int masters = 1;           // сколько окон в главном столбце
};

inline const char* id(Kind k) {
    static const char* const IDS[KIND_COUNT] = { "float", "tile", "monocle", "grid" };
    return k < KIND_COUNT ? IDS[k] : IDS[0];
}
inline const char* title(Kind k) {
    static const char* const NAMES[KIND_COUNT] = { "Плавающие", "Плитка", "Монокль", "Сетка" };
    return k < KIND_COUNT ? NAMES[k] : NAMES[0];
}
inline Kind byId(const char* s) {
    for (int k = 0; k < KIND_COUNT; ++k) {
        const char* a = id((Kind)k);
        const char* b = s;
        while (*a && *a == *b) { ++a; ++b; }
        if (!*a && !*b) return (Kind)k;
    }
    return FLOAT;
}

// n прямоугольников, сверху вниз в столбце r: высота делится поровну, остаток у последнего.
inline void column(Rect r, int n, int gap, Rect* out) {
    if (n <= 0) return;
    int h = (r.h - gap * (n - 1)) / n;
    for (int i = 0; i < n; ++i) {
        int y = r.y + i * (h + gap);
        out[i] = Rect(r.x, y, r.w, i == n - 1 ? r.bottom() - y : h);
    }
}

inline void tile(Rect a, int n, const Params& p, Rect* out) {
    int masters = imin(imax(p.masters, 1), n);
    if (n == masters) { column(a, n, p.gap, out); return; }
    int permille = iclamp(p.masterPermille, 200, 800);
    int mw = (a.w - p.gap) * permille / 1000;
    column(Rect(a.x, a.y, mw, a.h), masters, p.gap, out);
    column(Rect(a.x + mw + p.gap, a.y, a.right() - (a.x + mw + p.gap), a.h), n - masters, p.gap, out + masters);
}

inline void grid(Rect a, int n, int gap, Rect* out) {
    int cols = 1;
    while (cols * cols < n) ++cols;
    int rows = (n + cols - 1) / cols;
    int h = (a.h - gap * (rows - 1)) / rows;
    int i = 0;
    for (int r = 0; r < rows; ++r) {
        int inRow = imin(cols, n - i);
        int y = a.y + r * (h + gap);
        int rh = r == rows - 1 ? a.bottom() - y : h;
        int w = (a.w - gap * (inRow - 1)) / inRow;
        for (int c = 0; c < inRow; ++c, ++i) {
            int x = a.x + c * (w + gap);
            out[i] = Rect(x, y, c == inRow - 1 ? a.right() - x : w, rh);
        }
    }
}

// Раскладка n окон по рабочей области wa; первое окно главное. Для FLOAT out не трогается
// и вернётся false: окна остаются на своих местах.
inline bool arrange(Kind k, Rect wa, int n, const Params& p, Rect* out) {
    if (k == FLOAT || n <= 0) return false;
    int gap = iclamp(p.gap, 0, 64);
    if (k == MONOCLE) {
        for (int i = 0; i < n; ++i) out[i] = wa;
        return true;
    }
    Rect a(wa.x + gap, wa.y + gap, wa.w - gap * 2, wa.h - gap * 2);
    if (a.w < 1 || a.h < 1) a = wa;
    if (k == TILE) tile(a, n, Params{ gap, p.masterPermille, p.masters }, out);
    else grid(a, n, gap, out);
    return true;
}
}
