// ЫвакОС - Арканоид. Двигай ракетку мышью, выбей все кирпичи.
#include "yvakos.h"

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
    int padX = YV_CANVAS_W / 2;
    int bx = YV_CANVAS_W / 2, by = 300, vx = 3, vy = -3;
    int lives = 3, score = 0, left = ROWS * COLS, over = 0, wonFlag = 0;
    int padY = YV_CANVAS_H - 28;
    static const unsigned rowCol[ROWS] = {0xD64B4B,0xE0853A,0xE8B923,0x49C24A,0x35C9E0,0x4A6FD6};
    char num[12];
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
            if (e.type == YV_EV_KEY && (over || wonFlag) && e.code == YV_KEY_SPACE) {
                initBricks(); lives = 3; score = 0; left = ROWS * COLS;
                over = wonFlag = 0; bx = YV_CANVAS_W / 2; by = 300; vx = 3; vy = -3;
            }
        }

        if (!over && !wonFlag) {
            bx += vx; by += vy;
            if (bx < 6) { bx = 6; vx = -vx; }
            if (bx > YV_CANVAS_W - 6) { bx = YV_CANVAS_W - 6; vx = -vx; }
            if (by < 40) { by = 40; vy = -vy; }
            // Ракетка.
            if (by >= padY - 6 && by <= padY + PH && bx >= padX - PW / 2 && bx <= padX + PW / 2 && vy > 0) {
                vy = -vy;
                vx = (bx - padX) / 8;     // угол зависит от точки удара
                if (vx == 0) vx = (bx & 1) ? 1 : -1;
            }
            if (by > YV_CANVAS_H) {
                if (--lives <= 0) over = 1;
                bx = padX; by = 290; vx = 3; vy = -3;
            }
            // Кирпичи.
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

        yv_clear(0x0E1622);
        for (int r = 0; r < ROWS; ++r)
            for (int c = 0; c < COLS; ++c)
                if (brick[r][c])
                    yv_rect(BX + c * (BW + 2), BY + r * (BH + 2), BW, BH, rowCol[r]);
        yv_rect(padX - PW / 2, padY, PW, PH, 0xECECEC);
        yv_rect(bx - 6, by - 6, 12, 12, 0xE8B923);
        yv_text(16, 16, "АРКАНОИД  Счёт:", 0xF0EADB);
        yv_utoa(score, num); yv_text(190, 16, num, 0xE8B923);
        yv_text(420, 16, "Жизни:", 0xF0EADB);
        yv_utoa(lives, num); yv_text(500, 16, num, 0xD64B4B);
        if (over)    yv_text(230, 200, "ПРОИГРЫШ - пробел заново", 0xD64B4B);
        if (wonFlag) yv_text(250, 200, "ПОБЕДА! - пробел заново", 0x49C24A);
        yv_flush();
        yv_wait();
    }
}
