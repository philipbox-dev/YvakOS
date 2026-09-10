// ЫвакОС - Понг против компьютера. Ракетка слева - мышь по вертикали. До 7 очков.
#include "yvakos.h"

#define PH 70
#define PW 12
#define LX 24
#define RX (YV_CANVAS_W - 24 - PW)

__attribute__((section(".text.start"))) void _start(void) {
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
            if (e.type == YV_EV_KEY && over && e.code == YV_KEY_SPACE) {
                ls = rs = 0; over = 0; bx = YV_CANVAS_W / 2; by = YV_CANVAS_H / 2; vx = 4; vy = 3;
            }
        }

        if (!over) {
            // ИИ справа.
            int target = by - PH / 2;
            if (ry < target) ry += 4; else if (ry > target) ry -= 4;
            if (ry < 30) ry = 30;
            if (ry > YV_CANVAS_H - PH) ry = YV_CANVAS_H - PH;

            bx += vx; by += vy;
            if (by < 30) { by = 30; vy = -vy; }
            if (by > YV_CANVAS_H - 6) { by = YV_CANVAS_H - 6; vy = -vy; }
            // Левая ракетка.
            if (bx <= LX + PW && bx >= LX && by >= ly && by <= ly + PH && vx < 0) {
                vx = -vx; vy += (by - (ly + PH / 2)) / 12;
            }
            // Правая ракетка.
            if (bx >= RX && bx <= RX + PW && by >= ry && by <= ry + PH && vx > 0) {
                vx = -vx; vy += (by - (ry + PH / 2)) / 12;
            }
            if (bx < 0)  { ++rs; bx = YV_CANVAS_W / 2; by = YV_CANVAS_H / 2; vx = 4;  vy = 3; }
            if (bx > YV_CANVAS_W) { ++ls; bx = YV_CANVAS_W / 2; by = YV_CANVAS_H / 2; vx = -4; vy = 3; }
            if (ls >= 7 || rs >= 7) over = 1;
        }

        yv_clear(0x0B141E);
        for (int y = 30; y < YV_CANVAS_H; y += 24) yv_rect(YV_CANVAS_W / 2 - 2, y, 4, 12, 0x2C3E54);
        yv_rect(LX, ly, PW, PH, 0x49C24A);
        yv_rect(RX, ry, PW, PH, 0xD64B4B);
        yv_rect(bx - 6, by - 6, 12, 12, 0xE8B923);
        yv_text(16, 8, "ПОНГ", 0xF0EADB);
        yv_utoa(ls, num); yv_text(YV_CANVAS_W / 2 - 60, 8, num, 0x49C24A);
        yv_utoa(rs, num); yv_text(YV_CANVAS_W / 2 + 48, 8, num, 0xD64B4B);
        if (over) {
            yv_text(250, 190, ls >= 7 ? "ТЫ ПОБЕДИЛ!" : "ПОБЕДИЛ КОМПЬЮТЕР", ls >= 7 ? 0x49C24A : 0xD64B4B);
            yv_text(240, 214, "Пробел - играть снова", 0xE7E0D0);
        }
        yv_flush();
        yv_wait();
    }
}
