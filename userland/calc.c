// ЫвакОС - калькулятор. Жми кнопки мышью. C - сброс. Целые числа.
#include "yvakos.h"

#define BX0 152
#define BY0 110
#define BWID 82
#define BHGT 64
#define GAP 6

static const char* LBL[4][4] = {
    {"7","8","9","/"},
    {"4","5","6","*"},
    {"1","2","3","-"},
    {"0","C","=","+"},
};

static void itoa_s(long v, char* out) {
    char t[24]; int i = 0, neg = 0;
    if (v < 0) { neg = 1; v = -v; }
    if (v == 0) t[i++] = '0';
    while (v) { t[i++] = '0' + (int)(v % 10); v /= 10; }
    int j = 0;
    if (neg) out[j++] = '-';
    while (i) out[j++] = t[--i];
    out[j] = 0;
}

static long acc = 0, entry = 0, shown = 0;
static char pending = 0;
static int fresh = 1, err = 0;

static void apply(void) {
    if (pending == '+') acc += entry;
    else if (pending == '-') acc -= entry;
    else if (pending == '*') acc *= entry;
    else if (pending == '/') { if (entry == 0) err = 1; else acc /= entry; }
}

static void press(char ch) {
    if (err && ch != 'C') return;
    if (ch >= '0' && ch <= '9') {
        if (fresh) { entry = 0; fresh = 0; }
        if (entry < 100000000L) entry = entry * 10 + (ch - '0');
        shown = entry;
    } else if (ch == 'C') {
        acc = entry = shown = 0; pending = 0; fresh = 1; err = 0;
    } else if (ch == '=') {
        if (pending) { apply(); pending = 0; }
        entry = acc; shown = acc; fresh = 1;
    } else { // операция + - * /
        if (pending) apply(); else acc = entry;
        shown = acc; pending = ch; fresh = 1;
    }
}

__attribute__((section(".text.start"))) void _start(void) {
    char buf[24];

    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            if (e.type == YV_EV_KEY) {           // и с клавиатуры тоже
                unsigned k = e.code;
                if (k >= '0' && k <= '9') press((char)k);
                else if (k == '+' || k == '-' || k == '*' || k == '/' || k == '=') press((char)k);
                else if (k == YV_KEY_ENTER) press('=');
                else if (k == 'c' || k == 'C') press('C');
            }
            if (e.type == YV_EV_CLICK) {
                for (int r = 0; r < 4; ++r)
                    for (int c = 0; c < 4; ++c) {
                        int x = BX0 + c * (BWID + GAP), y = BY0 + r * (BHGT + GAP);
                        if (e.x >= x && e.x < x + BWID && e.y >= y && e.y < y + BHGT)
                            press(LBL[r][c][0]);
                    }
            }
        }

        yv_clear(0x12202E);
        yv_text(BX0, 36, "КАЛЬКУЛЯТОР", 0xE8B923);
        // Экран.
        yv_rect(BX0, 60, 4 * (BWID + GAP) - GAP, 40, 0x0B1119);
        if (err) itoa_s(0, buf);
        itoa_s(shown, buf);
        const char* d = err ? "ОШИБКА" : buf;
        int len = 0; while (d[len]) ++len;
        yv_text(BX0 + 4 * (BWID + GAP) - GAP - 12 - len * 8, 72, d, err ? 0xD64B4B : 0x49C24A);
        // Кнопки.
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) {
                int x = BX0 + c * (BWID + GAP), y = BY0 + r * (BHGT + GAP);
                const char* L = LBL[r][c];
                unsigned bg = (L[0] >= '0' && L[0] <= '9') ? 0x35465E
                            : (L[0] == '=') ? 0xBE3A2B
                            : (L[0] == 'C') ? 0x8D6E00 : 0x2C7A4A;
                yv_rect(x, y, BWID, BHGT, bg);
                yv_text(x + BWID / 2 - 4, y + BHGT / 2 - 8, L, 0xF0EADB);
            }
        yv_flush();
        yv_wait();
    }
}
