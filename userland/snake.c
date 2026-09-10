// ЫвакОС - Змейка. W/A/S/D - поворот, ешь еду, не врежься в себя.
#include "yvakos.h"

#define GW 32
#define GH 19
#define CELL 18
#define OX 16
#define OY 28
#define MAXLEN (GW * GH)

static unsigned seed = 99u;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return (seed >> 16) & 0x7fff; }

static int sx[MAXLEN], sy[MAXLEN];

__attribute__((section(".text.start"))) void _start(void) {
    int len = 4, dx = 1, dy = 0, ndx = 1, ndy = 0;
    for (int i = 0; i < len; ++i) { sx[i] = 8 - i; sy[i] = 9; }
    int fx = 16, fy = 9, score = 0, over = 0, grav = 0;
    char num[12];

    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            if (e.type == YV_EV_KEY) {
                unsigned k = e.code;
                if (over && k == YV_KEY_SPACE) {     // рестарт
                    len = 4; dx = ndx = 1; dy = ndy = 0; score = 0; over = 0;
                    for (int i = 0; i < len; ++i) { sx[i] = 8 - i; sy[i] = 9; }
                    fx = 16; fy = 9;
                }
                if (yv_up(k)    && dy == 0) { ndx = 0; ndy = -1; }
                if (yv_down(k)  && dy == 0) { ndx = 0; ndy = 1; }
                if (yv_left(k)  && dx == 0) { ndx = -1; ndy = 0; }
                if (yv_right(k) && dx == 0) { ndx = 1; ndy = 0; }
            }
        }

        if (!over && ++grav >= 4) {
            grav = 0;
            dx = ndx; dy = ndy;
            int hx = sx[0] + dx, hy = sy[0] + dy;
            if (hx < 0 || hx >= GW || hy < 0 || hy >= GH) over = 1;
            for (int i = 0; i < len && !over; ++i)
                if (sx[i] == hx && sy[i] == hy) over = 1;
            if (!over) {
                for (int i = len; i > 0; --i) { sx[i] = sx[i - 1]; sy[i] = sy[i - 1]; }
                sx[0] = hx; sy[0] = hy;
                if (hx == fx && hy == fy) {
                    if (len < MAXLEN - 1) ++len;
                    score += 10;
                    fx = rnd() % GW; fy = rnd() % GH;
                }
            }
        }

        yv_clear(0x101A12);
        yv_rect(OX - 2, OY - 2, GW * CELL + 4, GH * CELL + 4, 0x29384F);
        yv_rect(OX, OY, GW * CELL, GH * CELL, 0x0B130C);
        yv_rect(OX + fx * CELL + 2, OY + fy * CELL + 2, CELL - 4, CELL - 4, 0xD64B4B);
        for (int i = 0; i < len; ++i)
            yv_rect(OX + sx[i] * CELL + 1, OY + sy[i] * CELL + 1, CELL - 2, CELL - 2,
                    i == 0 ? 0xE8B923 : 0x49C24A);
        yv_text(16, 6, "ЗМЕЙКА   Счёт:", 0xF0EADB);
        yv_utoa(score, num); yv_text(140, 6, num, 0xE8B923);
        if (over) {
            yv_rect(180, 170, 280, 60, 0x29384F);
            yv_text(210, 182, "ИГРА ОКОНЧЕНА", 0xD64B4B);
            yv_text(196, 206, "Пробел - заново", 0xE7E0D0);
        }
        yv_flush();
        yv_wait();
    }
}
