// ЫвакОС - секундомер: пример программы на yvlib.h и yvui.h (кадр, карточки, крупный
// шрифт стола). Пробел или кнопка - пуск и пауза, Enter - круг, R - сброс, Esc - выход.
// Лучший круг подсвечен зелёным, худший красным. Круги при выходе печатаются в терминал.
#include "yvlib.h"
#include "yvui.h"

#define MAX_W 1920
#define MAX_H 1200
#define MAX_LAPS 99

static u32* px;                      // кадр: память берётся yv_grow, в .bss он не влезает
static int W = 640, H = 400;
static u64 laps[MAX_LAPS];          // время круга (не нарастающее)
static int nlaps;

static void fmtTime(char* out, u64 cap, u64 ms) {
    yv_snprintf(out, cap, "%02u:%02u.%02u", (unsigned)(ms / 60000), (unsigned)(ms / 1000 % 60), (unsigned)(ms / 10 % 100));
}

typedef struct { int x, y, w, h; } box;
static int inside(box b, int x, int y) { return x >= b.x && y >= b.y && x < b.x + b.w && y < b.y + b.h; }

static void button(yg_fb* f, box b, u32 c, int hot) {
    yu_round_rect(f, b.x, b.y + 2, b.w, b.h, b.h / 2, 0x000000, 70);
    yu_pill(f, b.x, b.y, b.w, b.h, hot ? yg_mix(c, 0xFFFFFF, 40) : c, 256);
}
static void buttonText(box b, const char* s, u32 c) {
    u32 st = YV_STYLE(16, YV_W_BOLD);
    yv_text_ex(b.x + (b.w - yv_text_width_ex(s, st)) / 2, b.y + (b.h - 22) / 2, s, c, st);
}

__attribute__((section(".text.start"))) void _start(void) {
    yv_title("Секундомер");
    px = (u32*)yv_grow((u64)MAX_W * MAX_H * 4);
    if (!px) yv_exit();
    u64 ws = yv_window_size();
    W = (int)(ws >> 32); H = (int)(ws & 0xFFFFFFFF);
    if (W < 360) W = 360;
    if (H < 300) H = 300;
    if (W > MAX_W) W = MAX_W;
    if (H > MAX_H) H = MAX_H;
    yv_canvas(W, H);
    u64 base = 0, acc = 0, lastLap = 0;
    int running = 0, mx = -1, my = -1;
    for (;;) {
        u64 now = yv_ticks_ms();
        u64 cur = acc + (running ? now - base : 0);
        box bStart = { W / 2 - 170, 210, 160, 48 }, bLap = { W / 2 + 10, 210, 160, 48 };

        yg_fb f; yg_fb_init(&f, px, W, H, 0);
        yg_vgrad(&f, 0, H, 0x1A2130, 0x10141D);
        int cw = W - 48 < 520 ? W - 48 : 520;
        yu_card(&f, (W - cw) / 2, 24, cw, 260, 0x1E2533);
        button(&f, bStart, running ? 0x3A4458 : yu_accent(), inside(bStart, mx, my));
        button(&f, bLap, 0x2C3546, inside(bLap, mx, my));
        // Строки кругов: полоса длины круга, лучший и худший подсвечены.
        u64 best = ~0ull, worst = 0;
        for (int i = 0; i < nlaps; ++i) { if (laps[i] < best) best = laps[i]; if (laps[i] > worst) worst = laps[i]; }
        int rows = (H - 310) / 30;
        for (int i = 0; i < nlaps && i < rows; ++i) {
            int k = nlaps - 1 - i, y = 304 + i * 30;
            yu_round_rect(&f, (W - cw) / 2, y, cw, 26, 8, 0xFFFFFF, i % 2 ? 6 : 12);
            int bar = worst ? (int)((u64)(cw - 260) * laps[k] / worst) : 0;
            u32 bc = nlaps > 1 && laps[k] == best ? 0x5BD497 : nlaps > 1 && laps[k] == worst ? 0xE5484D : 0x5C6B85;
            yu_round_rect(&f, (W - cw) / 2 + 250, y + 10, bar, 6, 3, bc, 200);
        }
        yv_blit(px, W, H, 0, 0);

        char t[32], line[64];
        fmtTime(t, sizeof t, cur);
        u32 big = YV_STYLE(72, YV_W_BOLD) | YV_MONO;
        yv_text_ex((W - yv_text_width_ex(t, big)) / 2, 70, t, running ? 0xF2B229 : 0xF3EDE0, big);
        u32 small = YV_STYLE(14, YV_W_MEDIUM);
        const char* state = running ? "идёт" : cur ? "пауза" : "готов";
        yv_text_ex((W - yv_text_width_ex(state, small)) / 2, 44, state, 0x8C96A8, small);
        if (nlaps) {
            fmtTime(t, sizeof t, cur - lastLap);
            yv_snprintf(line, sizeof line, "круг %d: %s", nlaps + 1, t);
            yv_text_ex((W - yv_text_width_ex(line, small)) / 2, 168, line, 0xB8C0CF, small);
        }
        buttonText(bStart, running ? "Пауза" : cur ? "Дальше" : "Пуск", 0xFFFFFF);
        buttonText(bLap, running ? "Круг" : "Сброс", 0xE7E0D0);
        for (int i = 0; i < nlaps && i < rows; ++i) {
            int k = nlaps - 1 - i, y = 304 + i * 30;
            fmtTime(t, sizeof t, laps[k]);
            yv_snprintf(line, sizeof line, "Круг %d", k + 1);
            yv_text((W - cw) / 2 + 14, y + 3, line, 0xB8C0CF);
            yv_text_ex((W - cw) / 2 + 120, y + 3, t, 0xF3EDE0, YV_STYLE(15, YV_W_MEDIUM) | YV_MONO);
        }
        if (!nlaps) yv_text_ex((W - yv_text_width("Пробел - пуск, Enter - круг, R - сброс")) / 2, 310,
                               "Пробел - пуск, Enter - круг, R - сброс", 0x6B7588, 0);
        yv_flush();

        int doStart = 0, doLap = 0, doReset = 0;
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE || (e.type == YV_EV_KEY && e.code == 27)) {
                yv_printf("Секундомер, кругов: %d\n", nlaps);
                for (int i = 0; i < nlaps; ++i) { fmtTime(t, sizeof t, laps[i]); yv_printf("  %2d. %s\n", i + 1, t); }
                yv_exit();
            }
            if (e.type == YV_EV_RESIZE) {
                W = e.x < 360 ? 360 : e.x > MAX_W ? MAX_W : e.x;
                H = e.y < 300 ? 300 : e.y > MAX_H ? MAX_H : e.y;
                yv_canvas(W, H);
            }
            if (e.type == YV_EV_MOUSE) { mx = e.x; my = e.y; }
            if (e.type == YV_EV_CLICK && e.code == 0) {
                if (inside(bStart, e.x, e.y)) doStart = 1;
                if (inside(bLap, e.x, e.y)) { if (running) doLap = 1; else doReset = 1; }
            }
            if (e.type != YV_EV_KEY) continue;
            if (e.code == ' ') doStart = 1;
            else if (e.code == YV_KEY_ENTER) doLap = 1;
            else if (e.x == 'r') doReset = 1;
        }
        if (doStart) { if (running) acc += now - base; else base = now; running = !running; }
        if (doLap && cur && nlaps < MAX_LAPS) { laps[nlaps++] = cur - lastLap; lastLap = cur; }
        if (doReset) { running = 0; acc = 0; nlaps = 0; lastLap = 0; }
        yv_wait();
    }
}
