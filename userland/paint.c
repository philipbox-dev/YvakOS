// ЫвакОС - рисовалка (пиксель-арт). Палитра, рисование мышью, сохранение/загрузка.
// Формат файла .ыкр: "YKR1" + ширина(u16) + высота(u16) + W*H байт индексов палитры.
#include "yvakos.h"

#define PW 128          // логическая ширина в "пикселях"
#define PH 80           // логическая высота
#define BLK 4           // размер "пикселя" на экране
#define OX 64           // левый край холста
#define OY 56           // верх холста
#define SW_Y 10
#define SW_SZ 20
#define SW_GAP 22
#define FNAME "рисунок.ыкр"

// Палитра из 16 цветов. ДОЛЖНА совпадать с PAL[] в kernel/src/gui/gui.cpp (просмотрщик).
static const u32 PAL[16] = {
    0x101820, 0xF0EADB, 0x16202A, 0xBE3A2B, 0xE0853A, 0xE8B923, 0x49C24A, 0x2BB6A8,
    0x4A6FD6, 0x29384F, 0xB05BD6, 0xE57AB0, 0x8A5A2B, 0x9098A0, 0x86B6E0, 0xE7E0D0,
};

static unsigned char buf[PW * PH];
static unsigned char img[8 + PW * PH];

static void drawCell(int cx, int cy) {
    yv_rect(OX + cx * BLK, OY + cy * BLK, BLK, BLK, PAL[buf[cy * PW + cx]]);
}
static void redrawCanvas(void) {
    for (int y = 0; y < PH; ++y)
        for (int x = 0; x < PW; ++x) drawCell(x, y);
}
static void clearBuf(void) { for (int i = 0; i < PW * PH; ++i) buf[i] = 0; }

static void drawToolbar(int cur, const char* status) {
    yv_rect(0, 0, YV_CANVAS_W, 48, 0x202C3E);
    for (int i = 0; i < 16; ++i) {
        yv_rect(16 + i * SW_GAP, SW_Y, SW_SZ, SW_SZ, PAL[i]);
        if (i == cur) {                       // белая рамка у выбранного цвета
            yv_rect(16 + i * SW_GAP - 2, SW_Y - 2, SW_SZ + 4, 2, 0xFFFFFF);
            yv_rect(16 + i * SW_GAP - 2, SW_Y + SW_SZ, SW_SZ + 4, 2, 0xFFFFFF);
        }
    }
    yv_rect(380, 6, 26, 26, PAL[cur]);        // текущий цвет
    yv_rect(416, 8, 96, 24, 0xBE3A2B); yv_text(424, 14, "Сохранить", 0xF0EADB);
    yv_rect(520, 8, 96, 24, 0x2C7A4A); yv_text(530, 14, "Загрузить", 0xF0EADB);
    yv_rect(0, 376, YV_CANVAS_W, 24, 0x202C3E);
    yv_rect(16, 380, 120, 18, 0x8D6E00); yv_text(26, 381, "Очистить", 0xF0EADB);
    yv_text(150, 382, status, 0xE8B923);
}

static void saveImg(void) {
    img[0] = 'Y'; img[1] = 'K'; img[2] = 'R'; img[3] = '1';
    img[4] = PW & 0xFF; img[5] = (PW >> 8) & 0xFF;
    img[6] = PH & 0xFF; img[7] = (PH >> 8) & 0xFF;
    for (int i = 0; i < PW * PH; ++i) img[8 + i] = buf[i];
    yv_fs_write(FNAME, img, 8 + PW * PH);
}
static int loadImg(void) {
    long n = yv_fs_read(FNAME, img, sizeof(img));
    if (n < 8 + PW * PH) return 0;
    if (img[0] != 'Y' || img[1] != 'K' || img[2] != 'R' || img[3] != '1') return 0;
    for (int i = 0; i < PW * PH; ++i) buf[i] = img[8 + i] > 15 ? 0 : img[8 + i];
    return 1;
}

__attribute__((section(".text.start"))) void _start(void) {
    clearBuf();
    int cur = 3;                              // красный по умолчанию
    const char* status = "Рисуй мышью. Выбери цвет сверху.";

    yv_clear(0x394A63);
    yv_rect(OX - 2, OY - 2, PW * BLK + 4, PH * BLK + 4, 0xBE3A2B);   // рамка холста
    drawToolbar(cur, status);
    redrawCanvas();
    yv_flush();

    for (;;) {
        int dirty = 0;
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();

            if (e.type == YV_EV_KEY &&
                (e.code == 'c' || e.code == 'C' || e.code == 0x441 || e.code == 0x421)) {
                clearBuf(); redrawCanvas(); status = "Очищено"; drawToolbar(cur, status); dirty = 1;
            }

            int mx = -1, my = -1;
            if (e.type == YV_EV_CLICK) { mx = e.x; my = e.y; }
            else if (e.type == YV_EV_MOUSE && e.code == 1) { mx = e.x; my = e.y; }
            if (mx < 0) continue;

            if (my >= SW_Y && my < SW_Y + SW_SZ && mx >= 16 && mx < 16 + 16 * SW_GAP) {
                int i = (mx - 16) / SW_GAP;
                if (i >= 0 && i < 16) { cur = i; status = ""; drawToolbar(cur, status); dirty = 1; }
            } else if (my >= 8 && my < 32 && mx >= 416 && mx < 512) {
                saveImg(); status = "Сохранено: рисунок.ыкр"; drawToolbar(cur, status); dirty = 1;
            } else if (my >= 8 && my < 32 && mx >= 520 && mx < 616) {
                if (loadImg()) { redrawCanvas(); status = "Загружено"; }
                else status = "Файл не найден";
                drawToolbar(cur, status); dirty = 1;
            } else if (my >= 380 && my < 398 && mx >= 16 && mx < 136) {
                clearBuf(); redrawCanvas(); status = "Очищено"; drawToolbar(cur, status); dirty = 1;
            } else {
                int cx = (mx - OX) / BLK, cy = (my - OY) / BLK;
                if (cx >= 0 && cx < PW && cy >= 0 && cy < PH) {
                    buf[cy * PW + cx] = cur; drawCell(cx, cy); dirty = 1;
                }
            }
        }
        if (dirty) yv_flush();
        yv_wait();
    }
}
