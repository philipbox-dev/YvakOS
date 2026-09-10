// ЫвакОС - фрактал Мандельброта (целочисленная арифметика). Клик - приблизить, R - сброс.
#include "yvakos.h"

#define Q 65536          // фиксированная точка 16.16
#define BLK 2            // блок 2×2 пикселя -> 320×200 расчётов
#define MAXIT 80

static long centerX, centerY, span;   // центр и ширина области (в фикс. точке)

static unsigned col(int it) {
    static const unsigned p[16] = {
        0x000933,0x06146B,0x0B248C,0x1A3BB0,0x3560C0,0x5A8AD0,0x86B6E0,0xC2E4F2,
        0xF2E8C2,0xE0B070,0xD08838,0xB05818,0x7A340A,0x4A1C06,0x2A0E03,0x120500};
    return (it >= MAXIT) ? 0x000000 : p[it & 15];
}

static void render(void) {
    long step = span / 320; if (step < 1) step = 1;
    for (int by = 0; by < 200; ++by) {
        long cy = centerY + (long)(by - 100) * step;
        for (int bx = 0; bx < 320; ++bx) {
            long cx = centerX + (long)(bx - 160) * step;
            long zx = 0, zy = 0;
            int it = 0;
            for (; it < MAXIT; ++it) {
                long zx2 = (zx * zx) >> 16;
                long zy2 = (zy * zy) >> 16;
                if (zx2 + zy2 > (4L << 16)) break;
                zy = ((zx * zy) >> 15) + cy;   // 2*zx*zy
                zx = zx2 - zy2 + cx;
            }
            yv_rect(bx * BLK, by * BLK, BLK, BLK, col(it));
        }
    }
    yv_rect(0, 0, YV_CANVAS_W, 18, 0x29384F);
    yv_text(6, 1, "МАНДЕЛЬБРОТ - клик: приблизить ×2,  R: сброс", 0xF0EADB);
    yv_flush();
}

static void resetView(void) {
    centerX = -(7L * Q) / 10;   // -0.7
    centerY = 0;
    span = 7L * Q / 2;          // 3.5
}

__attribute__((section(".text.start"))) void _start(void) {
    resetView();
    render();

    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            if (e.type == YV_EV_KEY && (e.code == 'r' || e.code == 'R' ||
                                        e.code == 0x43A || e.code == 0x41A)) {
                resetView(); render();
            }
            if (e.type == YV_EV_CLICK) {
                long step = span / 320; if (step < 1) step = 1;
                int bx = e.x / BLK, by = e.y / BLK;
                centerX += (long)(bx - 160) * step;
                centerY += (long)(by - 100) * step;
                if (span > 64) span /= 2;     // предел приближения
                render();
            }
        }
        yv_wait();
    }
}
