// ЫвакОС - калькулятор. Мышь или клавиатура: цифры, + - * /, Enter или =, Backspace -
// стереть знак, Esc или C - сброс, % - процент, щелчок по табло - копировать результат.
// Считает в double (программа собрана с SSE, см. USER_FP_PROGS в Makefile).
#include "yvui.h"

#define MAX_W 1280
#define MAX_H 1000

// Подписи - массив символов, а не указателей: адрес строки в константе указывал бы
// туда, где программа лежала при компоновке, а не туда, куда её загрузили.
static const char LBL[5][4][4] = {
    { "C", "±", "%", "/" },
    { "7", "8", "9", "*" },
    { "4", "5", "6", "-" },
    { "1", "2", "3", "+" },
    { "0", ".", "<", "=" },
};

static u32* px;
static int W = 420, H = 560;
static double acc, entry;
static char pending;
static char text[32] = "0";             // что набрано сейчас
static char hist[64];                   // строка над табло: "12 + 30 ="
static int fresh = 1, err, copiedUntil;

static int slen(const char* s) { int n = 0; while (s[n]) ++n; return n; }
static double dabs(double v) { return v < 0 ? -v : v; }

// Число в строку: до 12 значащих цифр, без хвостовых нулей, большие - с порядком.
static void fmt(double v, char* out) {
    if (v != v) { yu_cat(out, "ошибка"); return; }
    if (v < 0) { yu_cat(out, "-"); v = -v; }
    int e = 0;
    if (v != 0 && (v >= 1e12 || v < 1e-9)) {
        while (v >= 10) { v /= 10; ++e; }
        while (v < 1) { v *= 10; --e; }
    }
    // Округление до 12 значащих цифр: 0.1 + 0.2 показывается как 0.3.
    int id = 1; { double m = v; while (m >= 10) { m /= 10; ++id; } }
    double half = 0.5; for (int i = 0; i < 12 - id; ++i) half /= 10;
    v += half;
    unsigned long ip = (unsigned long)v;
    char t[24]; int n = 0;
    do { t[n++] = (char)('0' + ip % 10); ip /= 10; } while (ip && n < 22);
    char o[48]; int k = 0;
    while (n) o[k++] = t[--n];
    int digits = k;
    double fr = v - (double)(unsigned long)v;
    if (digits < 12 && fr > 1e-12) {
        o[k++] = '.';
        for (int i = 0; i < 12 - digits; ++i) { fr *= 10; int d = (int)fr; o[k++] = (char)('0' + d); fr -= d; }
        while (o[k - 1] == '0') --k;
        if (o[k - 1] == '.') --k;
    }
    o[k] = 0;
    yu_cat(out, o);
    if (e) { yu_cat(out, "e"); if (e < 0) { yu_cat(out, "-"); e = -e; } yu_catn(out, (u32)e); }
}

static double parse(const char* s) {
    double v = 0, scale = 0; int neg = 0;
    if (*s == '-') { neg = 1; ++s; }
    for (; *s; ++s) {
        if (*s == '.') { scale = 1; continue; }
        v = v * 10 + (*s - '0');
        if (scale) scale *= 10;
    }
    if (scale) v /= scale;
    return neg ? -v : v;
}

static void show(double v) { text[0] = 0; fmt(v, text); }

static void apply(void) {
    if (pending == '+') acc += entry;
    else if (pending == '-') acc -= entry;
    else if (pending == '*') acc *= entry;
    else if (pending == '/') { if (entry == 0) err = 1; else acc /= entry; }
    if (dabs(acc) > 1e300) err = 1;
}

static void opText(char* d, char op) {
    if (op == '/') yu_cat(d, " ÷ ");
    else if (op == '*') yu_cat(d, " × ");
    else if (op == '-') yu_cat(d, " − ");
    else yu_cat(d, " + ");
}

static void press(char ch) {
    if (err && ch != 'C') return;
    if ((ch >= '0' && ch <= '9') || ch == '.') {
        if (fresh) { text[0] = 0; fresh = 0; }
        int n = slen(text);
        if (ch == '.') { for (int i = 0; i < n; ++i) if (text[i] == '.') return; if (!n) { text[0] = '0'; text[1] = 0; n = 1; } }
        if (n == 1 && text[0] == '0' && ch != '.') n = 0;
        if (n < 16) { text[n] = ch; text[n + 1] = 0; }
        entry = parse(text);
    } else if (ch == 'C') {
        acc = entry = 0; pending = 0; fresh = 1; err = 0; text[0] = '0'; text[1] = 0; hist[0] = 0;
    } else if (ch == '<') {
        if (fresh) return;
        int n = slen(text);
        if (n > 1) text[n - 1] = 0; else { text[0] = '0'; text[1] = 0; }
        entry = parse(text);
    } else if (ch == 's') {                       // ±
        entry = -entry; show(entry); fresh = 0;
    } else if (ch == '%') {
        entry = pending == '+' || pending == '-' ? acc * entry / 100 : entry / 100; show(entry);
    } else if (ch == '=') {
        if (!pending) return;
        hist[0] = 0; fmt(acc, hist); opText(hist, pending); fmt(entry, hist); yu_cat(hist, " =");
        apply(); pending = 0;
        entry = acc; show(acc); fresh = 1;
    } else {
        if (pending && !fresh) apply(); else if (!pending) acc = entry;
        pending = ch; fresh = 1;
        hist[0] = 0; fmt(acc, hist); opText(hist, ch);
        show(acc);
    }
}

typedef struct { int x, y, w, h; } box;
static box keyBox(int r, int c) {
    int pad = 16, gap = 10, top = H * 2 / 7 + 10;
    int bw = (W - pad * 2 - gap * 3) / 4, bh = (H - top - pad - gap * 4) / 5;
    box b = { pad + c * (bw + gap), top + r * (bh + gap), bw, bh };
    return b;
}
static char keyOf(int r, int c) { char ch = LBL[r][c][0]; return r == 0 && c == 1 ? 's' : ch; }

__attribute__((section(".text.start"))) void _start(void) {
    yv_title("Калькулятор");
    px = (u32*)yv_grow((u64)MAX_W * MAX_H * 4);
    if (!px) yv_exit();
    u64 ws = yv_window_size();
    W = (int)(ws >> 32); H = (int)(ws & 0xFFFFFFFF);
    if (W < 300) W = 300; if (W > MAX_W) W = MAX_W;
    if (H < 360) H = 360; if (H > MAX_H) H = MAX_H;
    yv_canvas(W, H);
    int mx = -1, my = -1, down = -1;
    u32 acc_ = yu_accent();
    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            if (e.type == YV_EV_RESIZE) {
                W = e.x < 300 ? 300 : e.x > MAX_W ? MAX_W : e.x;
                H = e.y < 360 ? 360 : e.y > MAX_H ? MAX_H : e.y;
                yv_canvas(W, H);
            }
            if (e.type == YV_EV_KEY) {
                unsigned k = e.code;
                if ((k >= '0' && k <= '9') || k == '.' || k == ',') press(k == ',' ? '.' : (char)k);
                else if (k == '+' || k == '-' || k == '*' || k == '/' || k == '=' || k == '%') press((char)k);
                else if (k == YV_KEY_ENTER) press('=');
                else if (k == YV_KEY_BKSP) press('<');
                else if (k == 27 || e.x == 'c') press('C');
            }
            if (e.type == YV_EV_MOUSE) { mx = e.x; my = e.y; if (!(e.code & 1)) down = -1; }
            if (e.type == YV_EV_CLICK && e.code == 0) {
                for (int r = 0; r < 5; ++r)
                    for (int c = 0; c < 4; ++c) {
                        box b = keyBox(r, c);
                        if (e.x >= b.x && e.x < b.x + b.w && e.y >= b.y && e.y < b.y + b.h) { press(keyOf(r, c)); down = r * 4 + c; }
                    }
                if (e.y < H * 2 / 7) { yv_clip_set(text, (u64)slen(text)); copiedUntil = (int)yv_ticks_ms() + 1200; }
            }
        }

        yg_fb f; yg_fb_init(&f, px, W, H, 0);
        yg_vgrad(&f, 0, H, 0x1C2331, 0x11151E);
        for (int r = 0; r < 5; ++r)
            for (int c = 0; c < 4; ++c) {
                box b = keyBox(r, c);
                char ch = keyOf(r, c);
                int digit = (ch >= '0' && ch <= '9') || ch == '.';
                u32 bg = ch == '=' ? acc_ : digit ? 0x2C3546 : r == 0 ? 0x3A4458 : 0x26303F;
                if (c == 3 && ch != '=' && pending == ch && fresh) bg = yg_mix(bg, acc_, 140);
                int hot = mx >= b.x && my >= b.y && mx < b.x + b.w && my < b.y + b.h;
                if (hot) bg = yg_mix(bg, 0xFFFFFF, down == r * 4 + c ? 60 : 24);
                yu_round_rect(&f, b.x, b.y + 2, b.w, b.h, 14, 0x000000, 60);
                yu_round_rect(&f, b.x, b.y, b.w, b.h, 14, bg, 256);
                yu_round_rect(&f, b.x + 1, b.y + 1, b.w - 2, b.h / 2, 13, 0xFFFFFF, 8);
            }
        yv_blit(px, W, H, 0, 0);

        // Табло: история мелко, число крупно, шрифт сжимается, если не влезает.
        u32 hs = YV_STYLE(15, YV_W_REGULAR);
        yv_text_ex(W - 20 - yv_text_width_ex(hist, hs), 18, hist, 0x8C96A8, hs);
        const char* d = err ? "Ошибка" : text;
        int size = H / 9 > 64 ? 64 : H / 9;
        u32 ds = YV_STYLE(size, YV_W_MEDIUM);
        while (size > 18 && yv_text_width_ex(d, ds) > W - 40) { size -= 4; ds = YV_STYLE(size, YV_W_MEDIUM); }
        yv_text_ex(W - 20 - yv_text_width_ex(d, ds), H * 2 / 7 - size - 22, d, err ? 0xE5484D : 0xF3EDE0, ds);
        if ((int)yv_ticks_ms() < copiedUntil) yv_text_ex(20, 18, "скопировано", acc_, hs);
        for (int r = 0; r < 5; ++r)
            for (int c = 0; c < 4; ++c) {
                box b = keyBox(r, c);
                const char* L = LBL[r][c];
                if (L[0] == '<') L = "⌫";
                else if (L[0] == '/') L = "÷";
                else if (L[0] == '*') L = "×";
                else if (L[0] == '-') L = "−";
                u32 ks = YV_STYLE(b.h / 3 > 30 ? 30 : b.h / 3 < 14 ? 14 : b.h / 3, YV_W_MEDIUM);
                yv_text_ex(b.x + (b.w - yv_text_width_ex(L, ks)) / 2, b.y + (b.h - (b.h / 3) * 3 / 2) / 2, L, 0xF3EDE0, ks);
            }
        yv_flush();
        yv_wait();
    }
}
