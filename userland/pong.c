// ЫвакОС - Понг против компьютера. Ракетка слева - мышь по вертикали. До 7 очков.
#include "yvui.h"

static int trailX[8], trailY[8];

#define PH 70
#define PW 12
#define LX 24
#define RX (YV_CANVAS_W - 24 - PW)

__attribute__((section(".text.start"))) void _start(void) {
    yv_title("Понг");
    int ly = 165, ry = 165;
    int bx = YV_CANVAS_W / 2, by = YV_CANVAS_H / 2, vx = 4, vy = 3;
    int ls = 0, rs = 0, over = 0;
    char num[12];

    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            if (e.type == YV_EV_MOUSE) {
                ly = e.y - PH / 2;
                if (ly < 30) ly = 30;
                if (ly > YV_CANVAS_H - PH) ly = YV_CANVAS_H - PH;
            }
            if (e.type == YV_EV_KEY && over && (e.code == YV_KEY_SPACE || yv_restart(e.code))) {
                ls = rs = 0; over = 0; bx = YV_CANVAS_W / 2; by = YV_CANVAS_H / 2; vx = 4; vy = 3;
            }
        }

        if (!over) {
            int target = by - PH / 2;
            if (ry < target) ry += 4; else if (ry > target) ry -= 4;
            if (ry < 30) ry = 30;
            if (ry > YV_CANVAS_H - PH) ry = YV_CANVAS_H - PH;

            bx += vx; by += vy;
            if (by < 30) { by = 30; vy = -vy; }
            if (by > YV_CANVAS_H - 6) { by = YV_CANVAS_H - 6; vy = -vy; }

            if (bx <= LX + PW && bx >= LX && by >= ly && by <= ly + PH && vx < 0) {
                vx = -vx; vy += (by - (ly + PH / 2)) / 12;
            }

            if (bx >= RX && bx <= RX + PW && by >= ry && by <= ry + PH && vx > 0) {
                vx = -vx; vy += (by - (ry + PH / 2)) / 12;
            }
            if (bx < 0)  { ++rs; bx = YV_CANVAS_W / 2; by = YV_CANVAS_H / 2; vx = 4;  vy = 3; }
            if (bx > YV_CANVAS_W) { ++ls; bx = YV_CANVAS_W / 2; by = YV_CANVAS_H / 2; vx = -4; vy = 3; }
            if (ls >= 7 || rs >= 7) over = 1;
        }

        yg_fb f; yg_frame(&f, YV_CANVAS_W, YV_CANVAS_H);   // кадр по окну: чётко при любом размере
        yg_vgrad(&f, 0, YV_CANVAS_H, 0x0F1A2A, 0x0A111C);
        yu_round_rect(&f, 8, 8, YV_CANVAS_W - 16, YV_CANVAS_H - 16, 16, 0xFFFFFF, 10);
        for (int y = 24; y < YV_CANVAS_H - 16; y += 22) yu_round_rect(&f, YV_CANVAS_W / 2 - 2, y, 4, 12, 2, 0x2C3E54, 256);
        yg_circle(&f, YV_CANVAS_W / 2, YV_CANVAS_H / 2, 46, 0x1A2638, 0);
        // След мяча: кольцо последних положений, гаснет к хвосту.
        for (int i = 7; i > 0; --i) { trailX[i] = trailX[i - 1]; trailY[i] = trailY[i - 1]; }
        trailX[0] = bx; trailY[0] = by;
        for (int i = 7; i >= 1; --i) yg_circle(&f, trailX[i], trailY[i], 6 - i / 2, yg_mix(0x0F1A2A, 0xF2B229, 150 - i * 18), 1);
        yu_round_rect(&f, LX, ly, PW, PH, 6, 0x5BD497, 256);
        yu_round_rect(&f, RX, ry, PW, PH, 6, 0xE5484D, 256);
        yu_round_rect(&f, LX + 2, ly + 3, 3, PH - 6, 1, 0xFFFFFF, 60);
        yu_round_rect(&f, RX + 2, ry + 3, 3, PH - 6, 1, 0xFFFFFF, 60);
        yg_circle(&f, bx, by, 9, yg_mix(0x0F1A2A, 0xF2B229, 70), 1);
        yg_circle(&f, bx, by, 6, 0xF2B229, 1);
        if (over) yu_dialog(&f, 340, 104);
        yg_present(&f);
        u32 big = YV_STYLE(40, YV_W_BOLD);
        yv_utoa(ls, num); yv_text_ex(YV_CANVAS_W / 2 - 30 - yv_text_width_ex(num, big), 20, num, 0x5BD497, big);
        yv_utoa(rs, num); yv_text_ex(YV_CANVAS_W / 2 + 30, 20, num, 0xE5484D, big);
        if (over) {
            yu_dialog_line(&f, 104, 0, ls >= 7 ? "Ты победил!" : "Победил компьютер", ls >= 7 ? 0x5BD497 : 0xFF7A6B);
            yu_dialog_line(&f, 104, 2, "Пробел - играть снова", 0xB8C0CF);
        }
        yv_flush();
        yv_wait();
    }
}
