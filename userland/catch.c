// ЫвакОС - аркада "Лови": двигай корзину мышью, лови падающие блоки.
#include "yvui.h"

static const u32 FRUIT[4] = { 0xE5484D, 0xF2B229, 0x5BD497, 0xC18CFF };

static unsigned seed = 2463534242u;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return (seed >> 16) & 0x7fff; }

__attribute__((section(".text.start"))) void _start(void) {
    yv_title("Лови!");
    seed = yv_random32() | 1;
    int kind = 0, fall = 0;
    int basketX = YV_CANVAS_W / 2;
    int bw = 80, bh = 14, by = YV_CANVAS_H - 34;
    int objX = rnd() % (YV_CANVAS_W - 20), objY = YU_BAR_H, speed = 4;
    int score = 0, lives = 3;
    yv_record rec = { 0, 0, 0 };

    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            // После проигрыша - заново щелчком, пробелом или R.
            if (lives == 0 && ((e.type == YV_EV_CLICK) || (e.type == YV_EV_KEY && (e.code == YV_KEY_SPACE || yv_restart(e.code))))) {
                score = 0; lives = 3; speed = 4; objY = YU_BAR_H;
            }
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
                    if (speed < 12 && score % 3 == 0) ++speed;
                } else if (lives > 0) {
                    --lives;
                }
                objY = YU_BAR_H;
                objX = rnd() % (YV_CANVAS_W - 20);
                kind = rnd() % 4;
            }
        }

        ++fall;
        yg_fb f; yg_frame(&f, YV_CANVAS_W, YV_CANVAS_H);   // кадр по окну: чётко при любом размере
        yg_vgrad(&f, 0, YV_CANVAS_H, 0x1B2740, 0x2A1E2E);
        yg_rect(&f, 0, by + bh + 6, YV_CANVAS_W, YV_CANVAS_H - by - bh - 6, 0x1A2A1E);     // земля
        // Плод: круг с бликом и черенком.
        int fx = objX + 8, fy = objY + 8;
        yg_circle(&f, fx, fy + 2, 10, 0x000000, 1);
        yg_circle(&f, fx, fy, 10, FRUIT[kind], 1);
        yg_circle(&f, fx - 3, fy - 3, 3, yg_mix(FRUIT[kind], 0xFFFFFF, 150), 1);
        yg_rect(&f, fx, fy - 13, 2, 4, 0x6B4A2B);
        // Корзина: трапеция из полос и обод.
        for (int i = 0; i < bh + 6; ++i) {
            int inset = i / 3, w2 = bw - inset * 2;
            yg_rect(&f, basketX - w2 / 2, by + i, w2, 1, (i / 3) & 1 ? 0xB07A45 : 0xC98E52);
        }
        yu_round_rect(&f, basketX - bw / 2 - 3, by - 3, bw + 6, 6, 3, 0x8A5A2E, 256);
        yu_bar(&f);
        if (lives == 0) yu_dialog(&f, 340, 104);
        yg_present(&f);
        unsigned best = yv_record_tick(&rec, "catch.rec", lives == 0, (unsigned)score);
        char right[64]; right[0] = 0;
        yu_cat(right, "счёт "); yu_catn(right, (u32)score); yu_cat(right, "   жизни ");
        for (int i = 0; i < lives; ++i) yu_cat(right, "♥");
        yu_cat(right, "   рекорд "); yu_catn(right, best);
        yu_bar_text(YV_CANVAS_W, "Лови!", right);
        if (lives == 0) { yu_dialog_line(&f, 104, 0, "Игра окончена", 0xFF7A6B); yu_dialog_line(&f, 104, 2, "Щелчок, пробел или R - заново", 0xB8C0CF); }
        yv_flush();
        yv_wait();
    }
}
