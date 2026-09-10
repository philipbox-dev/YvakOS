// ЫвакОС - Тетрис. A/D - двигать, W - поворот, S - мягкий сброс, пробел - бросок.
#include "yvakos.h"

#define BW 10
#define BH 20
#define CELL 18
#define X0 60
#define Y0 18

static unsigned seed = 22695477u;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return (seed >> 16) & 0x7fff; }

// 7 фигур × 4 поворота, маска 4×4 (бит = 0x8000 >> (r*4+c)).
static const unsigned short SH[7][4] = {
    {0x0F00,0x2222,0x00F0,0x4444}, // I
    {0x6600,0x6600,0x6600,0x6600}, // O
    {0x4E00,0x4640,0x0E40,0x4C40}, // T
    {0x6C00,0x4620,0x06C0,0x8C40}, // S
    {0xC600,0x2640,0x0C60,0x4C80}, // Z
    {0x8E00,0x6440,0x0E20,0x44C0}, // J
    {0x2E00,0x4460,0x0E80,0xC440}, // L
};
static const unsigned COL[7] = {0x35C9E0,0xE8B923,0xB05BD6,0x49C24A,0xD64B4B,0x4A6FD6,0xE0853A};

static unsigned board[BH][BW];

static int collide(int t, int rot, int px, int py) {
    unsigned short m = SH[t][rot & 3];
    for (int i = 0; i < 16; ++i)
        if (m & (0x8000 >> i)) {
            int c = px + (i % 4), r = py + (i / 4);
            if (c < 0 || c >= BW || r >= BH) return 1;
            if (r >= 0 && board[r][c]) return 1;
        }
    return 0;
}

static void lockPiece(int t, int rot, int px, int py) {
    unsigned short m = SH[t][rot & 3];
    for (int i = 0; i < 16; ++i)
        if (m & (0x8000 >> i)) {
            int c = px + (i % 4), r = py + (i / 4);
            if (r >= 0) board[r][c] = COL[t];
        }
}

static int clearLines(void) {
    int n = 0;
    for (int r = BH - 1; r >= 0; --r) {
        int full = 1;
        for (int c = 0; c < BW; ++c) if (!board[r][c]) { full = 0; break; }
        if (full) {
            for (int rr = r; rr > 0; --rr)
                for (int c = 0; c < BW; ++c) board[rr][c] = board[rr - 1][c];
            for (int c = 0; c < BW; ++c) board[0][c] = 0;
            ++n; ++r; // пересмотреть ту же строку
        }
    }
    return n;
}

__attribute__((section(".text.start"))) void _start(void) {
    int t = rnd() % 7, nxt = rnd() % 7, rot = 0, px = 3, py = 0;
    int score = 0, lines = 0, over = 0, grav = 0;
    char num[12];

    for (;;) {
        int delay = 18 - lines / 8; if (delay < 4) delay = 4;

        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            if (over) continue;
            if (e.type == YV_EV_KEY) {
                unsigned k = e.code;
                if (yv_left(k)  && !collide(t, rot, px - 1, py)) --px;
                else if (yv_right(k) && !collide(t, rot, px + 1, py)) ++px;
                else if (yv_up(k) && !collide(t, rot + 1, px, py)) ++rot;
                else if (yv_down(k) && !collide(t, rot, px, py + 1)) ++py;
                else if (k == YV_KEY_SPACE) { while (!collide(t, rot, px, py + 1)) ++py; grav = 1000; }
            }
        }

        if (!over && ++grav >= delay) {
            grav = 0;
            if (!collide(t, rot, px, py + 1)) ++py;
            else {
                lockPiece(t, rot, px, py);
                int n = clearLines();
                lines += n;
                static const int pts[5] = {0,40,100,300,1200};
                score += pts[n];
                t = nxt; nxt = rnd() % 7; rot = 0; px = 3; py = 0;
                if (collide(t, rot, px, py)) over = 1;
            }
        }

        // Отрисовка.
        yv_clear(0x121A26);
        yv_rect(X0 - 3, Y0 - 3, BW * CELL + 6, BH * CELL + 6, 0x29384F);
        yv_rect(X0, Y0, BW * CELL, BH * CELL, 0x0C1119);
        for (int r = 0; r < BH; ++r)
            for (int c = 0; c < BW; ++c)
                if (board[r][c])
                    yv_rect(X0 + c * CELL, Y0 + r * CELL, CELL - 1, CELL - 1, board[r][c]);
        if (!over) {
            unsigned short m = SH[t][rot & 3];
            for (int i = 0; i < 16; ++i)
                if (m & (0x8000 >> i)) {
                    int c = px + i % 4, rr = py + i / 4;
                    if (rr >= 0) yv_rect(X0 + c * CELL, Y0 + rr * CELL, CELL - 1, CELL - 1, COL[t]);
                }
        }

        // Боковая панель.
        int sx = X0 + BW * CELL + 24;
        yv_text(sx, 24, "ТЕТРИС", 0xE8B923);
        yv_text(sx, 70, "Счёт:", 0xE7E0D0);  yv_utoa(score, num); yv_text(sx + 56, 70, num, 0xF0EADB);
        yv_text(sx, 96, "Линии:", 0xE7E0D0); yv_utoa(lines, num); yv_text(sx + 56, 96, num, 0xF0EADB);
        yv_text(sx, 140, "Дальше:", 0xE7E0D0);
        unsigned short mn = SH[nxt][0];
        for (int i = 0; i < 16; ++i)
            if (mn & (0x8000 >> i))
                yv_rect(sx + (i % 4) * 16, 160 + (i / 4) * 16, 15, 15, COL[nxt]);
        yv_text(sx, 250, "A/D - бок", 0x9FB0C2);
        yv_text(sx, 272, "W - поворот", 0x9FB0C2);
        yv_text(sx, 294, "S - вниз", 0x9FB0C2);
        yv_text(sx, 316, "Пробел - бросок", 0x9FB0C2);
        if (over) { yv_text(sx, 360, "ИГРА ОКОНЧЕНА", 0xD64B4B); }
        yv_flush();
        yv_wait();
    }
}
