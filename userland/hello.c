// ЫвакОС - пример GUI-программы на C (кольцо 3).
// Рисует окно, считает кадры, ставит точки по кликам мыши, выходит по клавише.
#include "yvakos.h"

static void utoa(unsigned v, char* out) {
    char tmp[12]; int i = 0;
    if (v == 0) { out[0] = '0'; out[1] = 0; return; }
    while (v) { tmp[i++] = '0' + (v % 10); v /= 10; }
    int j = 0;
    while (i) out[j++] = tmp[--i];
    out[j] = 0;
}

#define MAX_DOTS 256
static int dotx[MAX_DOTS], doty[MAX_DOTS];
static int ndots = 0;

__attribute__((section(".text.start"))) void _start(void) {
    unsigned frame = 0;
    for (;;) {
        // Фон и шапка.
        yv_clear(0x202C3E);
        yv_rect(0, 0, YV_CANVAS_W, 46, 0xBE3A2B);
        yv_text(16, 14, "Привет! Это программа на C для ЫвакОС.", 0xF0EADB);

        yv_text(16, 70,  "Я работаю в кольце 3 и рисую через системные вызовы.", 0xE7E0D0);
        yv_text(16, 96,  "Клик мышью - ставлю точку. Любая клавиша - выход.", 0xE7E0D0);

        char num[12]; utoa(frame, num);
        yv_text(16, 140, "Кадр:", 0xE8B923);
        yv_text(80, 140, num, 0xF0EADB);

        // Нарисованные точки.
        for (int i = 0; i < ndots; ++i)
            yv_rect(dotx[i] - 2, doty[i] - 2, 5, 5, 0xE8B923);

        yv_flush();

        // События.
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_KEY || e.type == YV_EV_CLOSE) yv_exit();
            if (e.type == YV_EV_CLICK && ndots < MAX_DOTS) {
                dotx[ndots] = e.x; doty[ndots] = e.y; ++ndots;
            }
        }

        ++frame;
        yv_wait();
    }
}
