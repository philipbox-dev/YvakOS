// ЫвакОС - запись строк и рамок в буфер клеток текстового режима (textvideo.hpp).
// Всё в столбцах и строках, никаких точек: экран Командира и консоли думают как DOS.
#pragma once
#include "textvideo.hpp"
#include "../ui/core.hpp"
#include "../ui/text.hpp"

namespace yvak::desk::tgrid {
using namespace tvideo;
using ui::utf8Decode;
using ui::utf8Encode;
using ui::imax;
using ui::imin;

inline int cpCount(const char* s, int len = -1) {
    int n = 0;
    for (int i = 0; s[i] && (len < 0 || i < len); ++i) if ((static_cast<u8>(s[i]) & 0xC0) != 0x80) ++n;
    return n;
}

struct Grid {
    void fill(int c, int r, int w, int h, u8 bg) {
        for (int y = r; y < r + h; ++y) for (int x = c; x < c + w; ++x) put(x, y, ' ', GRAY, bg);
    }

    // Строка с фоном. width > 0 - добить пробелами или обрезать до ширины в клетках.
    void text(int c, int r, const char* s, u8 fg, u8 bg, int width = -1) {
        int n = 0;
        for (int i = 0; s && s[i] && (width < 0 || n < width);) {
            u32 cp;
            int k = utf8Decode(s + i, -1, cp);
            if (k <= 0) break;
            i += k;
            put(c + n++, r, cp == '\t' ? ' ' : cp, fg, bg);
        }
        for (; n < width; ++n) put(c + n, r, ' ', fg, bg);
    }

    // Рамка псевдографикой CP866. double_ - двойная линия, как у панелей Нортона.
    void box(int c, int r, int w, int h, u8 fg, u8 bg, bool double_, const char* title = nullptr) {
        u32 H = double_ ? 0x2550 : 0x2500, V = double_ ? 0x2551 : 0x2502;
        fill(c, r, w, h, bg);
        put(c, r, double_ ? 0x2554 : 0x250C, fg, bg);
        put(c + w - 1, r, double_ ? 0x2557 : 0x2510, fg, bg);
        put(c, r + h - 1, double_ ? 0x255A : 0x2514, fg, bg);
        put(c + w - 1, r + h - 1, double_ ? 0x255D : 0x2518, fg, bg);
        for (int i = 1; i < w - 1; ++i) { put(c + i, r, H, fg, bg); put(c + i, r + h - 1, H, fg, bg); }
        for (int j = 1; j < h - 1; ++j) { put(c, r + j, V, fg, bg); put(c + w - 1, r + j, V, fg, bg); }
        if (title && title[0]) {
            int tl = cpCount(title) + 2;
            if (tl > w - 2) tl = w - 2;
            int tx = c + (w - tl) / 2;
            put(tx, r, ' ', fg, bg);
            text(tx + 1, r, title, fg, bg, tl - 2);
            put(tx + tl - 1, r, ' ', fg, bg);
        }
    }
};
}
