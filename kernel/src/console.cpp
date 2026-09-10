// ЫвакОС - реализация текстовой консоли (с областью вывода).
#include "console.hpp"
#include "framebuffer.hpp"
#include "font.hpp"
#include "lib/string.h"

namespace yvak::console {

namespace {

u32 g_fg = 0, g_bg = 0;
u64 g_x0 = 0, g_y0 = 0;     // левый верхний угол области (пиксели)
u64 g_wpx = 0, g_hpx = 0;   // размеры области (пиксели)
u64 g_cols = 0, g_rows = 0; // в символах
u64 g_col = 0, g_row = 0;   // курсор (символы)

void drawGlyph(u32 codepoint, u64 cellX, u64 cellY) {
    u64 px = g_x0 + cellX * font::width();
    u64 py = g_y0 + cellY * font::height();
    fb::fillRect(px, py, font::width(), font::height(), g_bg);
    font::blitGlyph(codepoint, px, py, [](u64 dx, u64 dy, u8 cov) {
        fb::blendPixel(dx, dy, g_fg, cov);
    });
}

void newline() {
    g_col = 0;
    ++g_row;
    if (g_row >= g_rows) {
        // Скролл вверх на одну текстовую строку копированием пикселей.
        // Строка целиком уходит в memcpy: побайтовый цикл был заметен на глаз,
        // когда в терминал сыпался вывод программы.
        //
        // Отсечение тут обязательно, и это не перестраховка: окно терминала
        // можно утащить за левый край экрана, тогда g_x0 приезжает сюда
        // "отрицательным" (u64 завернулся), и memcpy уходил писать в чужую
        // память. Ловилось это не сразу и не здесь.
        u32 gh = font::height();
        i64 cx = (i64)g_x0, cy = (i64)g_y0, cw = (i64)g_wpx, ch = (i64)g_hpx;
        if (fb::clipTo(cx, cy, cw, ch) && ch > (i64)gh) {
            for (i64 y = 0; y + (i64)gh < ch; ++y)
                memcpy(fb::rowPtr(cy + y) + cx, fb::rowPtr(cy + y + gh) + cx, (u64)cw * 4);
            fb::markDirty((u64)cx, (u64)cy, (u64)cw, (u64)ch);   // скролл писал в буфер напрямую
        }
        fb::fillRect(g_x0, g_y0 + (g_rows - 1) * gh, g_wpx, gh, g_bg);
        g_row = g_rows - 1;
    }
}

} // namespace

void setColors(u32 fgHex, u32 bgHex) {
    g_fg = fb::packHex(fgHex);
    g_bg = fb::packHex(bgHex);
}

void clear() {
    fb::fillRect(g_x0, g_y0, g_wpx, g_hpx, g_bg);
    g_col = 0; g_row = 0;
}

void init(u64 x, u64 y, u64 wpx, u64 hpx, u32 fgHex, u32 bgHex) {
    g_x0 = x; g_y0 = y; g_wpx = wpx; g_hpx = hpx;
    setColors(fgHex, bgHex);
    u32 gw = font::width(); if (!gw) gw = 8;
    u32 gh = font::height(); if (!gh) gh = 16;
    g_cols = g_wpx / gw;
    g_rows = g_hpx / gh;
    clear();
}

void putChar(u32 codepoint) {
    if (codepoint == '\n') { newline(); return; }
    if (codepoint == '\r') { g_col = 0; return; }
    if (codepoint == '\t') { g_col = (g_col + 4) & ~3ull; if (g_col >= g_cols) newline(); return; }
    if (codepoint == 8) {  // backspace
        if (g_col > 0) { --g_col; drawGlyph(' ', g_col, g_row); }
        return;
    }
    if (g_col >= g_cols) newline();
    drawGlyph(codepoint, g_col, g_row);
    ++g_col;
}

void print(const char* s) {
    while (*s) {
        u32 cp = 0;
        int len = font::decodeUtf8(s, cp);
        putChar(cp);
        s += len;
    }
}

void println(const char* s) { print(s); putChar('\n'); }

void printDec(u64 v) {
    char buf[21]; int i = 20; buf[i--] = 0;
    if (v == 0) { putChar('0'); return; }
    while (v && i >= 0) { buf[i--] = '0' + (v % 10); v /= 10; }
    print(&buf[i + 1]);
}

void printHex(u64 v) {
    const char* hex = "0123456789ABCDEF";
    print("0x");
    bool started = false;
    for (int shift = 60; shift >= 0; shift -= 4) {
        u8 nib = (v >> shift) & 0xF;
        if (nib || started || shift == 0) { putChar(hex[nib]); started = true; }
    }
}

} // namespace yvak::console
