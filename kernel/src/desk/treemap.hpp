// ЫвакОС - карта диска: прямоугольники площадью по размеру, близкие к квадратам
// (Bruls, Huizing, van Wijk, "Squarified Treemaps"). Без ядра, проверяет test_filetools.
#pragma once
#include "../types.h"

namespace yvak::desk::tmap {
struct Box { int x = 0, y = 0, w = 0, h = 0; };

// size по убыванию, все больше нуля. Прямоугольники покрывают area без щелей.
inline void layout(const u64* size, int n, Box area, Box* out) {
    double total = 0;
    for (int i = 0; i < n; ++i) total += (double)size[i];
    int i = 0;
    while (i < n) {
        if (area.w <= 0 || area.h <= 0) { for (; i < n; ++i) out[i] = Box{ area.x, area.y, 0, 0 }; return; }
        double side = area.w < area.h ? area.w : area.h, scale = (double)area.w * area.h / total;
        // Ряд растёт, пока худшая вытянутость не портится.
        double sum = 0, best = 1e300;
        int k = i;
        for (; k < n; ++k) {
            double s = sum + (double)size[k] * scale;
            double hi = (double)size[i] * scale, lo = (double)size[k] * scale;
            double a = side * side * hi / (s * s), b = s * s / (side * side * lo);
            double worst = a > b ? a : b;
            if (worst > best) break;
            best = worst; sum = s;
        }
        bool tall = area.w >= area.h;                  // ряд встаёт столбцом слева
        int thick = k == n ? (tall ? area.w : area.h) : (int)(sum / side + 0.5);
        int len = tall ? area.h : area.w, at = 0;
        double run = 0, row = 0;
        for (int j = i; j < k; ++j) row += (double)size[j];
        for (int j = i; j < k; ++j) {
            run += (double)size[j];
            int to = j == k - 1 ? len : (int)(run / row * len + 0.5);
            out[j] = tall ? Box{ area.x, area.y + at, thick, to - at } : Box{ area.x + at, area.y, to - at, thick };
            at = to;
        }
        if (tall) { area.x += thick; area.w -= thick; } else { area.y += thick; area.h -= thick; }
        total -= row;
        i = k;
    }
}
}
