// ЫвакОС - раскладка обзора рабочих столов: как разложить окна разных размеров, чтобы они
// были как можно крупнее и не налезали друг на друга. Проверяет tests/test_overview.cpp.
#pragma once
#include "../types.h"

namespace yvak::desk::overview {
struct Box { int x = 0, y = 0, w = 0, h = 0; };

// Вписать src в клетку cell по центру. Крупнее limit процентов своего размера не делать.
inline Box fitIn(Box src, Box cell, int limit) {
    if (src.w <= 0 || src.h <= 0 || cell.w <= 0 || cell.h <= 0) return Box{ cell.x, cell.y, 0, 0 };
    i64 w = (i64)src.w * limit / 100, h = (i64)src.h * limit / 100;
    if (w > cell.w) { h = h * cell.w / w; w = cell.w; }
    if (h > cell.h) { w = w * cell.h / h; h = cell.h; }
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    return Box{ cell.x + (cell.w - (int)w) / 2, cell.y + (cell.h - (int)h) / 2, (int)w, (int)h };
}

// n окон в area: gap между соседями, caption - место под подпись внизу клетки. Число
// столбцов берётся то, при котором окна вместе занимают больше всего места.
inline int arrange(const Box* src, int n, Box area, int gap, int caption, int limit, Box* out) {
    if (n <= 0) return 0;
    int best = 1;
    i64 bestArea = -1;
    for (int pass = 0; pass < 2; ++pass)
        for (int cols = pass ? best : 1; cols <= (pass ? best : n); ++cols) {
            int rows = (n + cols - 1) / cols;
            int cw = (area.w - gap * (cols - 1)) / cols, ch = (area.h - gap * (rows - 1)) / rows;
            i64 sum = 0;
            for (int i = 0; i < n; ++i) {
                int row = i / cols, inRow = row == rows - 1 ? n - row * cols : cols;
                int left = area.x + (area.w - inRow * cw - (inRow - 1) * gap) / 2;   // неполный ряд по центру
                Box b = fitIn(src[i], Box{ left + (i % cols) * (cw + gap), area.y + row * (ch + gap), cw, ch - caption }, limit);
                sum += (i64)b.w * b.h;
                if (pass) out[i] = b;
            }
            if (!pass && sum > bestArea) { bestArea = sum; best = cols; }
        }
    return best;
}
}
