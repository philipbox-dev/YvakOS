// ЫвакОС - "цифровой дождь" в духе Матрицы. Любая клавиша/закрытие - выход.
#include "yvgfx.h"

#define COLW 12
#define ROWH 16
#define NCOL (YV_CANVAS_W / COLW)
#define NROW (YV_CANVAS_H / ROWH)

static unsigned seed = 0xC0FFEEu;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return (seed >> 16) & 0x7fff; }

static int head[NCOL];
static int speed[NCOL];
static int tick[NCOL];

static char glyph(void) {
    int r = rnd() % 36;
    return (r < 10) ? (char)('0' + r) : (char)('A' + (r - 10));
}

__attribute__((section(".text.start"))) void _start(void) {
    for (int c = 0; c < NCOL; ++c) {
        head[c] = -(int)(rnd() % NROW);
        speed[c] = 1 + rnd() % 3;
        tick[c] = 0;
    }

    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE || e.type == YV_EV_KEY) yv_exit();
        }

        // Кадр по окну: буквы рисуются шрифтом в настоящем размере, а не растягиваются.
        yg_fb f; yg_frame(&f, YV_CANVAS_W, YV_CANVAS_H);
        yg_clear(&f, 0x000000);
        yg_present(&f);
        for (int c = 0; c < NCOL; ++c) {
            if (++tick[c] >= speed[c]) { tick[c] = 0; ++head[c]; }
            if (head[c] - NROW > NROW) {
                head[c] = -(int)(rnd() % 10);
                speed[c] = 1 + rnd() % 3;
            }
            int tailLen = 14;
            for (int t = 0; t < tailLen; ++t) {
                int row = head[c] - t;
                if (row < 0 || row >= NROW) continue;
                unsigned color;
                if (t == 0) color = 0xCFFFCF;
                else {
                    int g = 230 - t * 15; if (g < 40) g = 40;
                    color = (unsigned)g << 8;
                }
                char s[2]; s[0] = glyph(); s[1] = 0;
                yv_text(c * COLW + 2, row * ROWH, s, color);
            }
        }
        yv_flush();
        yv_wait();
    }
}
