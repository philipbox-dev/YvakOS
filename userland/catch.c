// ЫвакОС - аркада "Лови": двигай корзину мышью, лови падающие блоки.
#include "yvakos.h"

static unsigned seed = 2463534242u;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return (seed >> 16) & 0x7fff; }

__attribute__((section(".text.start"))) void _start(void) {
    int basketX = YV_CANVAS_W / 2;
    int bw = 80, bh = 14, by = YV_CANVAS_H - 34;
    int objX = rnd() % (YV_CANVAS_W - 20), objY = 0, speed = 4;
    int score = 0, lives = 3;

    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            if (e.type == YV_EV_MOUSE) {
                basketX = e.x;
                if (basketX < bw / 2) basketX = bw / 2;
                if (basketX > YV_CANVAS_W - bw / 2) basketX = YV_CANVAS_W - bw / 2;
            }
        }

        if (lives > 0) {
            objY += speed;
            if (objY + 16 >= by) {
                if (objX + 16 >= basketX - bw / 2 && objX <= basketX + bw / 2) {
                    ++score;
                    if (speed < 12 && score % 3 == 0) ++speed;   // ускорение
                } else if (lives > 0) {
                    --lives;
                }
                objY = 0;
                objX = rnd() % (YV_CANVAS_W - 20);
            }
        }

        yv_clear(0x14202E);
        yv_rect(0, 0, YV_CANVAS_W, 40, 0xBE3A2B);
        yv_text(12, 12, "Лови!  (мышь двигает корзину)", 0xF0EADB);
        char num[12];
        yv_text(400, 12, "Счёт:", 0xE8B923); yv_utoa(score, num); yv_text(460, 12, num, 0xF0EADB);
        yv_text(520, 12, "Жизни:", 0xE8B923); yv_utoa(lives, num); yv_text(600, 12, num, 0xF0EADB);

        yv_rect(objX, objY, 16, 16, 0xE8B923);
        yv_rect(basketX - bw / 2, by, bw, bh, 0xECECEC);

        if (lives == 0) {
            yv_text(250, 180, "ИГРА ОКОНЧЕНА", 0xBE3A2B);
            yv_text(200, 212, "Закрой окно крестиком вверху.", 0xF0EADB);
        }
        yv_flush();
        yv_wait();
    }
}
