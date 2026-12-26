// ЫвакОС - Жизнь Конвея. Пробел - пуск и пауза, мышь - рисовать (правая - стирать),
// R - случайное поле, C - очистить, G - ружьё Госпера, +/- скорость, S - один шаг.
// Молодые клетки светлые, старые остывают; умершие оставляют гаснущий след.
#include "yvui.h"

#define W 640
#define H 400
#define CELL 8
#define GW (W / CELL)
#define GH ((H - YU_BAR_H) / CELL)
#define OY (H - GH * CELL)

static unsigned char cur[GH][GW], nxt[GH][GW];
static unsigned char age[GH][GW];     // сколько поколений клетка жива (до 255)
static unsigned char trail[GH][GW];   // след умершей клетки, гаснет к нулю
static unsigned seed = 555u;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return (seed >> 16) & 0x7fff; }

static void step(void) {
    for (int r = 0; r < GH; ++r)
        for (int c = 0; c < GW; ++c) {
            int n = 0;
            for (int dr = -1; dr <= 1; ++dr)
                for (int dc = -1; dc <= 1; ++dc) {
                    if (!dr && !dc) continue;
                    n += cur[(r + dr + GH) % GH][(c + dc + GW) % GW];
                }
            nxt[r][c] = cur[r][c] ? (n == 2 || n == 3) : (n == 3);
        }
    for (int r = 0; r < GH; ++r)
        for (int c = 0; c < GW; ++c) {
            if (nxt[r][c]) { if (cur[r][c] && age[r][c] < 255) ++age[r][c]; else if (!cur[r][c]) age[r][c] = 0; }
            else if (cur[r][c]) trail[r][c] = 200;
            if (trail[r][c] && !nxt[r][c]) trail[r][c] = (unsigned char)(trail[r][c] * 7 / 8);
            cur[r][c] = nxt[r][c];
        }
}

static void clearAll(void) {
    for (int r = 0; r < GH; ++r) for (int c = 0; c < GW; ++c) cur[r][c] = age[r][c] = trail[r][c] = 0;
}
static void randomize(void) {
    clearAll();
    for (int r = 0; r < GH; ++r) for (int c = 0; c < GW; ++c) cur[r][c] = (rnd() % 5 == 0);
}
// Ружьё Госпера: выпускает планер каждые 30 поколений. Строки - ряды клеток.
static void gun(void) {
    static const char G[9][37] = {
        "........................O...........",
        "......................O.O...........",
        "............OO......OO............OO",
        "...........O...O....OO............OO",
        "OO........O.....O...OO..............",
        "OO........O...O.OO....O.O...........",
        "..........O.....O.......O...........",
        "...........O...O....................",
        "............OO......................",
    };
    clearAll();
    for (int r = 0; r < 9; ++r) for (int c = 0; c < 36; ++c) if (G[r][c] == 'O') cur[r + 3][c + 3] = 1;
}

// Цвет живой клетки по возрасту: от светлого акцента к холодному синему.
static u32 aliveColor(int a, u32 acc) {
    u32 young = yg_mix(acc, 0xFFFFFF, 110);
    if (a > 60) a = 60;
    return yg_mix(young, 0x3D6DB5, a * 256 / 60);
}

__attribute__((section(".text.start"))) void _start(void) {
    yv_title("Жизнь");
    yv_canvas(W, H);
    seed = yv_random32() | 1;
    randomize();
    int running = 0, tick = 0, gen = 0, speed = 3, mouseDown = 0, erase = 0;
    u32 acc = yu_accent();
    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            if (e.type == YV_EV_KEY) {
                unsigned k = e.code;
                if (k == YV_KEY_SPACE) running = !running;
                else if (e.x == 'c') { clearAll(); running = 0; gen = 0; }
                else if (e.x == 'r') { randomize(); gen = 0; }
                else if (e.x == 'g') { gun(); gen = 0; running = 1; }
                else if (e.x == 's') { step(); ++gen; }
                else if (k == '+' || k == '=') { if (speed > 1) --speed; }
                else if (k == '-' || k == '_') { if (speed < 12) ++speed; }
            }
            if (e.type == YV_EV_MOUSE) { mouseDown = (e.code & 3) != 0; erase = (e.code & 2) != 0; }
            if ((e.type == YV_EV_MOUSE && mouseDown) || e.type == YV_EV_CLICK) {
                if (e.type == YV_EV_CLICK) erase = e.code == 2;
                int c = e.x / CELL, r = (e.y - OY) / CELL;
                if (e.y >= OY && r < GH && c >= 0 && c < GW) { cur[r][c] = !erase; age[r][c] = 0; }
            }
        }
        if (running && ++tick >= speed) { tick = 0; step(); ++gen; }

        yg_fb f; yg_frame(&f, W, H);   // кадр по окну: чётко при любом размере
        yg_vgrad(&f, OY, H - OY, 0x0E131C, 0x0A0D14);
        int pop = 0;
        for (int r = 0; r < GH; ++r)
            for (int c = 0; c < GW; ++c) {
                int x = c * CELL, y = OY + r * CELL;
                if (cur[r][c]) { ++pop; yu_round_rect(&f, x + 1, y + 1, CELL - 1, CELL - 1, 2, aliveColor(age[r][c], acc), 256); }
                else if (trail[r][c] > 8) yg_rect(&f, x + 2, y + 2, CELL - 3, CELL - 3, yg_mix(0x0C1018, acc, trail[r][c] / 5));
            }
        yu_bar(&f);
        yg_present(&f);
        char right[64]; right[0] = 0;
        yu_cat(right, "поколение "); yu_catn(right, (u32)gen); yu_cat(right, "   живых "); yu_catn(right, (u32)pop);
        yu_bar_text(W, running ? "Жизнь · идёт" : "Жизнь · пауза", right);
        if (!running && !gen)
            yv_text_ex(14, H - 28, "Пробел - пуск   мышь - рисовать   G - ружьё   R - случайно   +/- скорость", 0xB8C0CF, YV_STYLE(13, YV_W_MEDIUM));
        yv_flush();
        yv_wait();
    }
}
