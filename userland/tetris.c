// ЫвакОС - Тетрис. A/D - двигать, W - поворот, S - мягкий сброс, пробел - бросок.
#include "yvui.h"

#define W 640
#define H 400
#define BW 10
#define BH 20
#define CELL 18
#define X0 ((W - BW * CELL) / 2 - 90)
#define Y0 ((H - BH * CELL) / 2)


// Клетка с объёмом: светлая кромка сверху, тень снизу. ghost - только контур (куда упадёт).
static void block(yg_fb* f, int x, int y, int s, u32 c, int ghost) {
    if (ghost) { yu_round_rect(f, x + 1, y + 1, s - 2, s - 2, 4, c, 70); return; }
    yu_round_rect(f, x + 1, y + 1, s - 2, s - 2, 4, yg_shade(c, 170), 256);
    yu_round_rect(f, x + 1, y + 1, s - 2, s - 4, 4, c, 256);
    yu_round_rect(f, x + 3, y + 2, s - 6, 3, 1, 0xFFFFFF, 80);
}

static unsigned seed = 22695477u;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return (seed >> 16) & 0x7fff; }

static const unsigned short SH[7][4] = {
    {0x0F00,0x2222,0x00F0,0x4444},
    {0x6600,0x6600,0x6600,0x6600},
    {0x4E00,0x4640,0x0E40,0x4C40},
    {0x6C00,0x4620,0x06C0,0x8C40},
    {0xC600,0x2640,0x0C60,0x4C80},
    {0x8E00,0x6440,0x0E20,0x44C0},
    {0x2E00,0x4460,0x0E80,0xC440},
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
            ++n; ++r;
        }
    }
    return n;
}

__attribute__((section(".text.start"))) void _start(void) {
    yv_title("Тетрис");
    yv_canvas(W, H);
    seed = yv_random32() | 1;
    int t = rnd() % 7, nxt = rnd() % 7, rot = 0, px = 3, py = 0;
    int score = 0, lines = 0, over = 0, grav = 0;
    char num[12];

    for (;;) {
        int delay = 18 - lines / 8; if (delay < 4) delay = 4;

        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            if (over) {
                // Заново: чистое поле, новый счёт.
                if (e.type == YV_EV_KEY && (e.code == YV_KEY_SPACE || yv_restart(e.code))) {
                    for (int r = 0; r < BH; ++r) for (int c = 0; c < BW; ++c) board[r][c] = 0;
                    t = rnd() % 7; nxt = rnd() % 7; rot = 0; px = 3; py = 0;
                    score = 0; lines = 0; over = 0; grav = 0;
                }
                continue;
            }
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

        yg_fb f; yg_frame(&f, W, H);   // кадр по окну: чётко при любом размере
        yg_vgrad(&f, 0, H, 0x1A2130, 0x0F131B);
        yu_card(&f, X0 - 8, Y0 - 8, BW * CELL + 16, BH * CELL + 16, 0x0C1119);
        for (int r = 0; r < BH; ++r)                       // тонкая сетка
            for (int c = 0; c < BW; ++c) yg_pixel(&f, X0 + c * CELL, Y0 + r * CELL, 0x1E2635);
        for (int r = 0; r < BH; ++r)
            for (int c = 0; c < BW; ++c)
                if (board[r][c]) block(&f, X0 + c * CELL, Y0 + r * CELL, CELL, board[r][c], 0);
        if (!over) {
            unsigned short m = SH[t][rot & 3];
            int gy = py; while (!collide(t, rot, px, gy + 1)) ++gy;
            for (int pass = 0; pass < 2; ++pass)
                for (int i = 0; i < 16; ++i)
                    if (m & (0x8000 >> i)) {
                        int c = px + i % 4, rr = (pass ? py : gy) + i / 4;
                        if (rr >= 0) block(&f, X0 + c * CELL, Y0 + rr * CELL, CELL, COL[t], !pass);
                    }
        }
        int sx = X0 + BW * CELL + 32, cw = W - sx - 24;
        yu_card(&f, sx, Y0 - 8, cw, 150, 0x1E2533);
        yu_card(&f, sx, Y0 + 160, cw, 100, 0x1E2533);
        unsigned short mn = SH[nxt][0];
        for (int i = 0; i < 16; ++i)
            if (mn & (0x8000 >> i)) block(&f, sx + cw / 2 - 32 + (i % 4) * 16, Y0 + 192 + (i / 4) * 16, 16, COL[nxt], 0);
        if (over) yu_dialog(&f, 300, 104);
        yg_present(&f);

        static yv_record rec;
        unsigned best = yv_record_tick(&rec, "tetris.rec", over, (unsigned)score);
        u32 lab = YV_STYLE(13, YV_W_MEDIUM), big = YV_STYLE(28, YV_W_BOLD);
        char t1[16];
        yv_text_ex(sx + 16, Y0 + 2, "СЧЁТ", 0x8C96A8, lab);
        yv_utoa((unsigned)score, t1); yv_text_ex(sx + 16, Y0 + 20, t1, 0xF3EDE0, big);
        yv_text_ex(sx + 16, Y0 + 66, "ЛИНИИ", 0x8C96A8, lab);
        yv_utoa((unsigned)lines, t1); yv_text_ex(sx + 16, Y0 + 84, t1, 0xF3EDE0, YV_STYLE(18, YV_W_BOLD));
        yv_text_ex(sx + cw / 2, Y0 + 66, "РЕКОРД", 0x8C96A8, lab);
        yv_utoa(best, t1); yv_text_ex(sx + cw / 2, Y0 + 84, t1, 0xF2B229, YV_STYLE(18, YV_W_BOLD));
        yv_text_ex(sx + 16, Y0 + 168, "ДАЛЬШЕ", 0x8C96A8, lab);
        yv_text_ex(sx, Y0 + 280, "← → двигать   ↑ поворот", 0x6B7588, lab);
        yv_text_ex(sx, Y0 + 300, "↓ быстрее   Пробел - бросок", 0x6B7588, lab);
        (void)num;
        if (over) { yu_dialog_line(&f, 104, 0, "Игра окончена", 0xFF7A6B); yu_dialog_line(&f, 104, 2, "Пробел - заново", 0xB8C0CF); }
        yv_flush();
        yv_wait();
    }
}
