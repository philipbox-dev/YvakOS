// ЫвакОС - 2048. W/A/S/D - сдвигать плитки, собери 2048.
#include "yvakos.h"

#define N 4
#define CELL 90
#define GAP 10
#define OX 140
#define OY 60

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

// Сдвиг одного ряда из 4 значений влево с объединением; возвращает прибавку к счёту.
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

static int move(int dir, int* score) {  // 0=влево 1=вправо 2=вверх 3=вниз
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
                else if (k == YV_KEY_SPACE && !canMove()) {   // рестарт
                    for (int r = 0; r < N; ++r) for (int c = 0; c < N; ++c) g[r][c] = 0;
                    score = 0; spawn(); spawn();
                }
                if (dir >= 0 && move(dir, &score)) spawn();
            }
        }

        yv_clear(0x1B1712);
        yv_text(OX, 24, "2048   Счёт:", 0xF0EADB);
        yv_utoa(score, num); yv_text(OX + 120, 24, num, 0xE8B923);
        yv_rect(OX - GAP, OY - GAP, N * (CELL + GAP) + GAP, N * (CELL + GAP) + GAP, 0x3A332B);
        for (int r = 0; r < N; ++r)
            for (int c = 0; c < N; ++c) {
                int x = OX + c * (CELL + GAP), y = OY + r * (CELL + GAP);
                int v = g[r][c];
                yv_rect(x, y, CELL, CELL, v ? tileColor(v) : 0x4A4137);
                if (v) {
                    yv_utoa(v, num);
                    int len = 0; while (num[len]) ++len;
                    yv_text(x + CELL / 2 - len * 4, y + CELL / 2 - 8, num, 0x2A1F12);
                }
            }
        if (!canMove()) {
            yv_text(OX, OY + N * (CELL + GAP) + 16, "Ходов нет. Пробел - заново.", 0xD64B4B);
        }
        yv_flush();
        yv_wait();
    }
}
