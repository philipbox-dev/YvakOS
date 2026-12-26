// ЫвакОС - 2048. W/A/S/D - сдвигать плитки, собери 2048.
#include "yvui.h"

#define N 4
#define W 640
#define H 400
#define GAP 10
#define CELL ((H - YU_BAR_H - 24 - GAP * (N + 1)) / N)
#define BOARD (N * (CELL + GAP) + GAP)
#define OX ((W - BOARD) / 2 + GAP)
#define OY (YU_BAR_H + 12 + GAP)


static unsigned seed = 7u;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return (seed >> 16) & 0x7fff; }

static int g[N][N];

static unsigned tileColor(int v) {
    switch (v) {
        case 2:    return 0xEEE4DA; case 4:    return 0xEDE0C8;
        case 8:    return 0xF2B179; case 16:   return 0xF59563;
        case 32:   return 0xF67C5F; case 64:   return 0xF65E3B;
        case 128:  return 0xEDCF72; case 256:  return 0xEDCC61;
        case 512:  return 0xEDC850; case 1024: return 0xEDC53F;
        default:   return 0xEDC22E;
    }
}

static void spawn(void) {
    int empty = 0;
    for (int r = 0; r < N; ++r) for (int c = 0; c < N; ++c) if (!g[r][c]) ++empty;
    if (!empty) return;
    int k = rnd() % empty;
    for (int r = 0; r < N; ++r)
        for (int c = 0; c < N; ++c)
            if (!g[r][c] && k-- == 0) { g[r][c] = (rnd() % 10 == 0) ? 4 : 2; return; }
}

static int slideRow(int* a, int* moved) {
    int tmp[N], n = 0, gain = 0;
    for (int i = 0; i < N; ++i) if (a[i]) tmp[n++] = a[i];
    int out[N]; for (int i = 0; i < N; ++i) out[i] = 0;
    int o = 0;
    for (int i = 0; i < n; ++i) {
        if (i + 1 < n && tmp[i] == tmp[i + 1]) { out[o] = tmp[i] * 2; gain += out[o]; ++o; ++i; }
        else out[o++] = tmp[i];
    }
    for (int i = 0; i < N; ++i) { if (a[i] != out[i]) *moved = 1; a[i] = out[i]; }
    return gain;
}

static int move(int dir, int* score) {
    int moved = 0;
    for (int i = 0; i < N; ++i) {
        int line[N];
        for (int j = 0; j < N; ++j) {
            int r, c;
            if (dir == 0) { r = i; c = j; }
            else if (dir == 1) { r = i; c = N - 1 - j; }
            else if (dir == 2) { r = j; c = i; }
            else { r = N - 1 - j; c = i; }
            line[j] = g[r][c];
        }
        *score += slideRow(line, &moved);
        for (int j = 0; j < N; ++j) {
            int r, c;
            if (dir == 0) { r = i; c = j; }
            else if (dir == 1) { r = i; c = N - 1 - j; }
            else if (dir == 2) { r = j; c = i; }
            else { r = N - 1 - j; c = i; }
            g[r][c] = line[j];
        }
    }
    return moved;
}

static int canMove(void) {
    for (int r = 0; r < N; ++r)
        for (int c = 0; c < N; ++c) {
            if (!g[r][c]) return 1;
            if (c + 1 < N && g[r][c] == g[r][c + 1]) return 1;
            if (r + 1 < N && g[r][c] == g[r + 1][c]) return 1;
        }
    return 0;
}

__attribute__((section(".text.start"))) void _start(void) {
    yv_canvas(W, H);
    seed = yv_random32() | 1;
    int score = 0;
    spawn(); spawn();
    char num[12];

    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            if (e.type == YV_EV_KEY) {
                unsigned k = e.code;
                int dir = -1;
                if (yv_left(k)) dir = 0; else if (yv_right(k)) dir = 1;
                else if (yv_up(k)) dir = 2; else if (yv_down(k)) dir = 3;
                else if ((k == YV_KEY_SPACE || yv_restart(k)) && !canMove()) {
                    for (int r = 0; r < N; ++r) for (int c = 0; c < N; ++c) g[r][c] = 0;
                    score = 0; spawn(); spawn();
                }
                if (dir >= 0 && move(dir, &score)) spawn();
            }
        }

        static yv_record rec;
        unsigned best = yv_record_tick(&rec, "2048.rec", !canMove(), (unsigned)score);
        yg_fb f; yg_frame(&f, W, H);   // кадр по окну: чётко при любом размере
        yg_vgrad(&f, 0, H, 0x221D17, 0x16120E);
        yu_bar(&f);
        yu_round_rect(&f, OX - GAP, OY - GAP, BOARD, BOARD, 14, 0x3A332B, 256);
        for (int r = 0; r < N; ++r)
            for (int c = 0; c < N; ++c) {
                int x = OX + c * (CELL + GAP), y = OY + r * (CELL + GAP), v = g[r][c];
                yu_round_rect(&f, x, y, CELL, CELL, 10, v ? tileColor(v) : 0x4A4137, 256);
                if (v >= 128) yu_round_rect(&f, x, y, CELL, CELL / 2, 10, 0xFFFFFF, 30);   // большие плитки блестят
            }
        if (!canMove()) yu_dialog(&f, 320, 100);
        yg_present(&f);
        char right[48]; right[0] = 0;
        yu_cat(right, "счёт "); yu_catn(right, (u32)score); yu_cat(right, "   рекорд "); yu_catn(right, best);
        yu_bar_text(W, "2048", right);
        for (int r = 0; r < N; ++r)
            for (int c = 0; c < N; ++c) {
                int v = g[r][c];
                if (!v) continue;
                yv_utoa(v, num);
                int size = v < 100 ? CELL / 2 : v < 1000 ? CELL * 2 / 5 : CELL / 3;
                u32 st = YV_STYLE(size, YV_W_BOLD);
                int x = OX + c * (CELL + GAP), y = OY + r * (CELL + GAP);
                yv_text_ex(x + (CELL - yv_text_width_ex(num, st)) / 2, y + (CELL - size * 3 / 2) / 2, num, v >= 8 ? 0xFFF8EC : 0x4A3B2A, st);
            }
        if (!canMove()) { yu_dialog_line(&f, 100, 0, "Ходов нет", 0xFF7A6B); yu_dialog_line(&f, 100, 2, "Пробел - заново", 0xB8C0CF); }
        yv_flush();
        yv_wait();
    }
}
