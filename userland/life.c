// ЫвакОС - Жизнь Конвея. Клик - клетка, Пробел - пуск/пауза, R - случайно, C - очистить.
#include "yvakos.h"

#define GW 64
#define GH 40
#define CELL 10
#define OX 0
#define OY 20

static unsigned seed = 555u;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return (seed >> 16) & 0x7fff; }

static signed char cur[GH][GW], nxt[GH][GW];

static void step(void) {
    for (int r = 0; r < GH; ++r)
        for (int c = 0; c < GW; ++c) {
            int n = 0;
            for (int dr = -1; dr <= 1; ++dr)
                for (int dc = -1; dc <= 1; ++dc) {
                    if (!dr && !dc) continue;
                    int rr = (r + dr + GH) % GH, cc = (c + dc + GW) % GW;
                    n += cur[rr][cc];
                }
            nxt[r][c] = (cur[r][c]) ? (n == 2 || n == 3) : (n == 3);
        }
    for (int r = 0; r < GH; ++r) for (int c = 0; c < GW; ++c) cur[r][c] = nxt[r][c];
}

__attribute__((section(".text.start"))) void _start(void) {
    int running = 0, tick = 0, gen = 0;
    char num[12];
    for (int r = 0; r < GH; ++r) for (int c = 0; c < GW; ++c) cur[r][c] = (rnd() % 5 == 0);

    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            if (e.type == YV_EV_KEY) {
                unsigned k = e.code;
                if (k == YV_KEY_SPACE) running = !running;
                if (k == 'c' || k == 'C' || k == 0x441 || k == 0x421) {
                    for (int r = 0; r < GH; ++r) for (int c = 0; c < GW; ++c) cur[r][c] = 0;
                    running = 0; gen = 0;
                }
                if (k == 'r' || k == 'R' || k == 0x43A || k == 0x41A) {
                    for (int r = 0; r < GH; ++r) for (int c = 0; c < GW; ++c) cur[r][c] = (rnd() % 5 == 0);
                    gen = 0;
                }
            }
            if ((e.type == YV_EV_CLICK || (e.type == YV_EV_MOUSE && e.code == 1))) {
                int c = (e.x - OX) / CELL, r = (e.y - OY) / CELL;
                if (r >= 0 && r < GH && c >= 0 && c < GW) cur[r][c] = 1;
            }
        }

        if (running && ++tick >= 3) { tick = 0; step(); ++gen; }

        yv_clear(0x0C1016);
        for (int r = 0; r < GH; ++r)
            for (int c = 0; c < GW; ++c)
                if (cur[r][c])
                    yv_rect(OX + c * CELL, OY + r * CELL, CELL - 1, CELL - 1, 0x49C24A);
        yv_rect(0, 0, YV_CANVAS_W, 18, 0x29384F);
        yv_text(6, 1, running ? "ЖИЗНЬ [идёт]  пробел-пауза R-случ C-чисто  Поколение:"
                              : "ЖИЗНЬ [пауза] пробел-пуск  R-случ C-чисто  клик-рисуй", 0xE7E0D0);
        if (running) { yv_utoa(gen, num); yv_text(560, 1, num, 0xE8B923); }
        yv_flush();
        yv_wait();
    }
}
