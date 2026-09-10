// ЫвакОС - Сапёр. Клик - открыть клетку. F - режим флажка. Открой все безопасные.
#include "yvakos.h"

#define GW 16
#define GH 12
#define MINES 28
#define CELL 30
#define OX 80
#define OY 50

static unsigned seed = 1234u;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return (seed >> 16) & 0x7fff; }

static signed char mine[GH][GW];   // 1 = мина
static signed char around[GH][GW]; // число мин рядом
static signed char shown[GH][GW];  // открыта
static signed char flag[GH][GW];   // флажок
static int flagMode = 0, over = 0, win = 0, started = 0;

static void reset(void) {
    for (int r = 0; r < GH; ++r) for (int c = 0; c < GW; ++c) {
        mine[r][c] = around[r][c] = shown[r][c] = flag[r][c] = 0;
    }
    int placed = 0;
    while (placed < MINES) {
        int r = rnd() % GH, c = rnd() % GW;
        if (!mine[r][c]) { mine[r][c] = 1; ++placed; }
    }
    for (int r = 0; r < GH; ++r) for (int c = 0; c < GW; ++c) {
        int n = 0;
        for (int dr = -1; dr <= 1; ++dr) for (int dc = -1; dc <= 1; ++dc) {
            int rr = r + dr, cc = c + dc;
            if (rr >= 0 && rr < GH && cc >= 0 && cc < GW && mine[rr][cc]) ++n;
        }
        around[r][c] = n;
    }
    over = win = 0;
}

static void reveal(int r, int c) {
    if (r < 0 || r >= GH || c < 0 || c >= GW) return;
    if (shown[r][c] || flag[r][c]) return;
    shown[r][c] = 1;
    if (around[r][c] == 0 && !mine[r][c])
        for (int dr = -1; dr <= 1; ++dr) for (int dc = -1; dc <= 1; ++dc)
            reveal(r + dr, c + dc);
}

static void checkWin(void) {
    for (int r = 0; r < GH; ++r) for (int c = 0; c < GW; ++c)
        if (!mine[r][c] && !shown[r][c]) return;
    win = 1;
}

__attribute__((section(".text.start"))) void _start(void) {
    reset(); started = 1;

    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            if (e.type == YV_EV_KEY) {
                if (e.code == 'f' || e.code == 'F' || e.code == 0x430 || e.code == 0x410) flagMode = !flagMode;
                if (e.code == YV_KEY_SPACE && (over || win)) { reset(); }
            }
            if (e.type == YV_EV_CLICK && !over && !win) {
                int c = (e.x - OX) / CELL, r = (e.y - OY) / CELL;
                if (e.x >= OX && e.y >= OY && r >= 0 && r < GH && c >= 0 && c < GW) {
                    if (flagMode) { if (!shown[r][c]) flag[r][c] = !flag[r][c]; }
                    else if (!flag[r][c]) {
                        if (mine[r][c]) over = 1;
                        else { reveal(r, c); checkWin(); }
                    }
                }
            }
        }

        yv_clear(0x1A2230);
        yv_text(OX, 16, over ? "СОНАР: БАХ! Пробел - заново" :
                        win  ? "ПОЛЕ ОЧИЩЕНО! Пробел - заново" :
                        flagMode ? "САПЁР  [режим: ФЛАЖОК]  F - переключить" :
                                   "САПЁР  [режим: копать]  F - флажок", 0xF0EADB);
        for (int r = 0; r < GH; ++r)
            for (int c = 0; c < GW; ++c) {
                int x = OX + c * CELL, y = OY + r * CELL;
                if (shown[r][c] || (over && mine[r][c])) {
                    yv_rect(x, y, CELL - 1, CELL - 1, mine[r][c] ? 0xD64B4B : 0xC9C0AD);
                    if (!mine[r][c] && around[r][c]) {
                        char s[2]; s[0] = '0' + around[r][c]; s[1] = 0;
                        static const unsigned nc[9] = {0,0x1F4FBE,0x2E7D32,0xC62828,0x6A1B9A,
                                                       0x8D6E00,0x00838F,0x37474F,0x000000};
                        yv_text(x + CELL / 2 - 4, y + CELL / 2 - 8, s, nc[around[r][c]]);
                    }
                } else {
                    yv_rect(x, y, CELL - 1, CELL - 1, 0x4A6FA0);
                    if (flag[r][c]) yv_rect(x + 9, y + 8, 12, 12, 0xE8B923);
                }
            }
        yv_flush();
        yv_wait();
    }
}
