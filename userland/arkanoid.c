// ЫвакОС - Арканоид. Двигай ракетку мышью, выбей все кирпичи.
#include "yvui.h"


#define COLS 12
#define ROWS 6
#define BX 20
#define BY 50
#define BW 48
#define BH 22
#define PW 96
#define PH 14

static signed char brick[ROWS][COLS];

static void initBricks(void) {
    for (int r = 0; r < ROWS; ++r) for (int c = 0; c < COLS; ++c) brick[r][c] = 1;
}

__attribute__((section(".text.start"))) void _start(void) {
    yv_title("Арканоид");
    int padX = YV_CANVAS_W / 2;
    int bx = YV_CANVAS_W / 2, by = 300, vx = 3, vy = -3;
    int lives = 3, score = 0, left = ROWS * COLS, over = 0, wonFlag = 0;
    int padY = YV_CANVAS_H - 28;
    static const unsigned rowCol[ROWS] = {0xD64B4B,0xE0853A,0xE8B923,0x49C24A,0x35C9E0,0x4A6FD6};
    char num[12];
    int heldL = 0, heldR = 0;
    initBricks();

    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            if (e.type == YV_EV_MOUSE) {
                padX = e.x;
                if (padX < PW / 2) padX = PW / 2;
                if (padX > YV_CANVAS_W - PW / 2) padX = YV_CANVAS_W - PW / 2;
            }
            // Стрелки или A/D: ракетка едет, пока клавиша нажата.
            if (e.type == YV_EV_KEY || e.type == YV_EV_KEYUP) {
                int down = e.type == YV_EV_KEY;
                if (yv_left((unsigned)e.x)) heldL = down;
                if (yv_right((unsigned)e.x)) heldR = down;
            }
            if (e.type == YV_EV_KEY && (over || wonFlag) && (e.code == YV_KEY_SPACE || yv_restart(e.code))) {
                initBricks(); lives = 3; score = 0; left = ROWS * COLS;
                over = wonFlag = 0; bx = YV_CANVAS_W / 2; by = 300; vx = 3; vy = -3;
            }
        }

        if (heldL) padX -= 7;
        if (heldR) padX += 7;
        if (padX < PW / 2) padX = PW / 2;
        if (padX > YV_CANVAS_W - PW / 2) padX = YV_CANVAS_W - PW / 2;
        if (!over && !wonFlag) {
            bx += vx; by += vy;
            if (bx < 6) { bx = 6; vx = -vx; }
            if (bx > YV_CANVAS_W - 6) { bx = YV_CANVAS_W - 6; vx = -vx; }
            if (by < 40) { by = 40; vy = -vy; }

            if (by >= padY - 6 && by <= padY + PH && bx >= padX - PW / 2 && bx <= padX + PW / 2 && vy > 0) {
                vy = -vy;
                vx = (bx - padX) / 8;
                if (vx == 0) vx = (bx & 1) ? 1 : -1;
            }
            if (by > YV_CANVAS_H) {
                if (--lives <= 0) over = 1;
                bx = padX; by = 290; vx = 3; vy = -3;
            }

            for (int r = 0; r < ROWS; ++r)
                for (int c = 0; c < COLS; ++c)
                    if (brick[r][c]) {
                        int x = BX + c * (BW + 2), y = BY + r * (BH + 2);
                        if (bx >= x && bx <= x + BW && by >= y && by <= y + BH) {
                            brick[r][c] = 0; --left; score += 10; vy = -vy;
                            if (left == 0) wonFlag = 1;
                        }
                    }
        }

        yg_fb f; yg_frame(&f, YV_CANVAS_W, YV_CANVAS_H);   // кадр по окну: чётко при любом размере
        yg_vgrad(&f, 0, YV_CANVAS_H, 0x141B2B, 0x0B0F18);
        for (int r = 0; r < ROWS; ++r)
            for (int c = 0; c < COLS; ++c)
                if (brick[r][c]) {
                    int x = BX + c * (BW + 2), y = BY + r * (BH + 2);
                    yu_round_rect(&f, x, y, BW, BH, 5, yg_shade(rowCol[r], 160), 256);
                    yu_round_rect(&f, x, y, BW, BH - 3, 5, rowCol[r], 256);
                    yu_round_rect(&f, x + 4, y + 2, BW - 8, 3, 1, 0xFFFFFF, 70);
                }
        yu_round_rect(&f, padX - PW / 2, padY + 3, PW, PH, PH / 2, 0x000000, 90);
        yu_round_rect(&f, padX - PW / 2, padY, PW, PH, PH / 2, 0xD8DEE9, 256);
        yu_round_rect(&f, padX - PW / 2 + 6, padY + 2, PW - 12, 3, 1, 0xFFFFFF, 160);
        yg_circle(&f, bx, by, 10, yg_mix(0x0B0F18, 0xF2B229, 60), 1);
        yg_circle(&f, bx, by, 6, 0xF2B229, 1);
        yg_circle(&f, bx - 2, by - 2, 2, 0xFFF1C9, 1);
        yu_bar(&f);
        if (over || wonFlag) yu_dialog(&f, 320, 104);
        yg_present(&f);
        static yv_record rec;
        unsigned best = yv_record_tick(&rec, "arkanoid.rec", over || wonFlag, (unsigned)score);
        char right[64]; right[0] = 0;
        yu_cat(right, "счёт "); yu_catn(right, (u32)score); yu_cat(right, "   жизни ");
        for (int i = 0; i < lives; ++i) yu_cat(right, "♥");
        yu_cat(right, "   рекорд "); yu_catn(right, best);
        yu_bar_text(YV_CANVAS_W, "Арканоид", right);
        (void)num;
        if (over)    { yu_dialog_line(&f, 104, 0, "Проигрыш", 0xFF7A6B); yu_dialog_line(&f, 104, 2, "Пробел - заново", 0xB8C0CF); }
        if (wonFlag) { yu_dialog_line(&f, 104, 0, "Победа!", 0x5BD497); yu_dialog_line(&f, 104, 2, "Пробел - заново", 0xB8C0CF); }
        yv_flush();
        yv_wait();
    }
}
