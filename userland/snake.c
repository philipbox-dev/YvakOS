// ЫвакОС - Змейка. W/A/S/D или стрелки - поворот, ешь яблоки, не врежься в себя.
// С каждым пятым яблоком змейка чуть быстрее.
#include "yvui.h"

#define W 640
#define H 400
#define GW 32
#define GH 17
#define CELL 18
#define OX ((W - GW * CELL) / 2)
#define OY (YU_BAR_H + (H - YU_BAR_H - GH * CELL) / 2)

#define MAXLEN (GW * GH)

static unsigned seed = 99u;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return (seed >> 16) & 0x7fff; }

static int sx[MAXLEN], sy[MAXLEN];

// Еда - не на змейке.
static void placeFood(int* fx, int* fy, int len) {
    for (int tries = 0; tries < 500; ++tries) {
        int x = rnd() % GW, y = rnd() % GH, hit = 0;
        for (int i = 0; i < len; ++i) if (sx[i] == x && sy[i] == y) { hit = 1; break; }
        if (!hit) { *fx = x; *fy = y; return; }
    }
}

static void drawSnake(yg_fb* f, int len, int dx, int dy, u32 acc) {
    // Тело: скруглённые звенья, перемычки между соседями, цвет от головы к хвосту.
    for (int i = len - 1; i >= 0; --i) {
        int x = OX + sx[i] * CELL, y = OY + sy[i] * CELL;
        u32 c = yg_mix(0x7EE08A, 0x2E8B57, len > 1 ? i * 256 / len : 0);
        if (i + 1 < len) {
            int px2 = OX + sx[i + 1] * CELL, py2 = OY + sy[i + 1] * CELL;
            int mx = x < px2 ? x : px2, my = y < py2 ? y : py2;
            if (sy[i] == sy[i + 1]) yg_rect(f, mx + CELL / 2, y + 3, CELL, CELL - 6, c);
            else yg_rect(f, x + 3, my + CELL / 2, CELL - 6, CELL, c);
        }
        yu_round_rect(f, x + 2, y + 2, CELL - 4, CELL - 4, 6, c, 256);
    }
    // Глаза смотрят по ходу.
    int hx = OX + sx[0] * CELL + CELL / 2, hy = OY + sy[0] * CELL + CELL / 2;
    int ex = dy ? 4 : 0, ey = dx ? 4 : 0;
    for (int s2 = -1; s2 <= 1; s2 += 2) {
        int cx = hx + dx * 3 + ex * s2, cy = hy + dy * 3 + ey * s2;
        yg_circle(f, cx, cy, 2, 0xFFFFFF, 1);
        yg_pixel(f, cx + dx, cy + dy, 0x101010);
    }
    (void)acc;
}

__attribute__((section(".text.start"))) void _start(void) {
    yv_title("Змейка");
    yv_canvas(W, H);
    seed = yv_random32() | 1;
    int len = 4, dx = 1, dy = 0, ndx = 1, ndy = 0;
    for (int i = 0; i < len; ++i) { sx[i] = 8 - i; sy[i] = 9; }
    int fx = 16, fy = 9, score = 0, over = 0, grav = 0, eaten = 0;
    char num[12];

    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            if (e.type == YV_EV_KEY) {
                unsigned k = e.code;
                if (over && (k == YV_KEY_SPACE || yv_restart(k))) {
                    len = 4; dx = ndx = 1; dy = ndy = 0; score = 0; over = 0;
                    for (int i = 0; i < len; ++i) { sx[i] = 8 - i; sy[i] = 9; }
                    fx = 16; fy = 9; eaten = 0;
                }
                if (yv_up(k)    && dy == 0) { ndx = 0; ndy = -1; }
                if (yv_down(k)  && dy == 0) { ndx = 0; ndy = 1; }
                if (yv_left(k)  && dx == 0) { ndx = -1; ndy = 0; }
                if (yv_right(k) && dx == 0) { ndx = 1; ndy = 0; }
            }
        }

        int period = 6 - eaten / 5; if (period < 2) period = 2;
        if (!over && ++grav >= period) {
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
                    score += 10; ++eaten;
                    placeFood(&fx, &fy, len);
                }
            }
        }

        yg_fb f; yg_frame(&f, W, H);   // кадр по окну: чётко при любом размере
        yg_vgrad(&f, 0, H, 0x13201A, 0x0C140F);
        yu_round_rect(&f, OX - 6, OY - 6, GW * CELL + 12, GH * CELL + 12, 12, 0x000000, 90);
        for (int r = 0; r < GH; ++r)                         // поле в шахматку, едва заметно
            for (int c = 0; c < GW; ++c)
                yg_rect(&f, OX + c * CELL, OY + r * CELL, CELL, CELL, (r + c) & 1 ? 0x15241B : 0x18291F);
        // Яблоко с листиком.
        int ax = OX + fx * CELL + CELL / 2, ay = OY + fy * CELL + CELL / 2 + 1;
        yg_circle(&f, ax, ay, CELL / 2 - 2, 0xE5484D, 1);
        yg_circle(&f, ax - 2, ay - 2, 2, 0xFF9A9E, 1);
        yg_rect(&f, ax, ay - CELL / 2 + 1, 2, 3, 0x6B4A2B);
        yg_rect(&f, ax + 2, ay - CELL / 2 + 1, 3, 2, 0x5BD497);
        drawSnake(&f, len, dx, dy, yu_accent());
        yu_bar(&f);
        if (over) yu_dialog(&f, 320, 104);
        yg_present(&f);
        static yv_record rec;
        unsigned best = yv_record_tick(&rec, "snake.rec", over, (unsigned)score);
        char right[48]; right[0] = 0;
        yu_cat(right, "счёт "); yu_catn(right, (u32)score); yu_cat(right, "   рекорд "); yu_catn(right, best);
        yu_bar_text(W, "Змейка", right);
        (void)num;
        if (over) { yu_dialog_line(&f, 104, 0, "Игра окончена", 0xFF7A6B); yu_dialog_line(&f, 104, 2, "Пробел или R - заново", 0xB8C0CF); }
        yv_flush();
        yv_wait();
    }
}
