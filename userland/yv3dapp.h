// ЫвакОС - общее для игр на Ыграни (yv3d.h): время кадра, размер картинки под окно и
// скорость компьютера, подписи поверх кадра, панель с подсказкой.
#ifndef YV3DAPP_H
#define YV3DAPP_H
#include "yvlib.h"
#include "yv3d.h"

typedef struct { u64 last, mark; int frames, fps; float q; } y3app;
static y3app y3a;

// Окно, движок и надпись на время, пока строится сцена.
static void y3a_open(const char* title, const char* wait) {
    yv_title(title);
    yv_canvas(960, 540);
    yv_clear(0x14243A);
    yv_text_center(480, 250, wait, 0xEBCA86);
    yv_flush();
    yv_srand(yv_random32());
    y3_init(1280, 800);
    y3a.q = 1;
}
// Начало кадра: сколько секунд прошло и какого размера рисовать. Кадр повторяет форму окна,
// а подробность подстраивается под скорость: тяжело - картинка мельче.
static float y3a_frame(int* w, int* h) {
    u64 now = yv_ticks_ms();
    if (!y3a.last) y3a.last = y3a.mark = now;
    float dt = y3_min((float)(now - y3a.last) / 1000, .05f);
    y3a.last = now;
    ++y3a.frames;
    if (now - y3a.mark >= 1000) {
        y3a.fps = (int)((u64)y3a.frames * 1000 / (now - y3a.mark));
        if (y3a.fps < 28 && y3a.q > .45f) y3a.q -= .12f;
        else if (y3a.fps > 55 && y3a.q < 1) y3a.q = y3_min(y3a.q + .06f, 1);
        y3a.frames = 0; y3a.mark = now;
    }
    u64 ws = yv_window_size();
    int ww = (int)(ws >> 32), wh = (int)(u32)ws;
    if (ww < 64 || wh < 64) { ww = 1280; wh = 720; }
    float k = y3_min(y3_min(1280.f / (float)ww, 800.f / (float)wh), 1) * y3a.q;
    *w = (int)((float)ww * k) & ~3; *h = (int)((float)wh * k) & ~1;
    return dt;
}
static float y3a_rnd(void) { return (float)(yv_rand() & 0x7FFF) / 32767; }

// ---- подписи ---- размеры заданы для кадра высотой 720 и пересчитываются под настоящий
static inline int y3a_px(float v) { return (int)(v * (float)y3g.h / 720); }
static inline u32 y3a_font(float size, u32 weight) { return YV_STYLE((int)y3_max(size * (float)y3g.h / 720, 12), weight); }
enum { Y3A_LEFT, Y3A_CENTER, Y3A_RIGHT };
static void y3a_text(int x, int y, const char* s, u32 color, u32 style, int align) {
    int w = align ? yv_text_width_ex(s, style) : 0;
    if (align) x -= align == Y3A_RIGHT ? w : w / 2;
    yv_text_ex(x + 1, y + 1, s, 0x101418, style);        // тень: светлое на светлом снегу иначе пропадает
    yv_text_ex(x, y, s, color, style);
}
// Панель посреди кадра. Первая и последняя строки выделены: название и что нажать.
static void y3a_panel(const char* rows, int stride, int n) {
    int w = y3g.w, h = y3g.h, bw = y3a_px(660), bh = y3a_px(30 + 34 * (float)n), x = (w - bw) / 2, y = (h - bh) / 2;
    yv_rect(x - 3, y - 3, bw + 6, bh + 6, 0xEBCA86);
    yv_rect(x, y, bw, bh, 0x14243A);
    for (int i = 0; i < n; ++i) {
        int mark = i == 0 || i == n - 1;
        y3a_text(w / 2, y + y3a_px(16 + 34 * (float)i), rows + i * stride, mark ? 0xEBCA86 : 0xF7EFDD, y3a_font(i ? 18 : 22, i ? YV_W_MEDIUM : YV_W_BOLD), Y3A_CENTER);
    }
}

// ---- удержание клавиш ---- стрелки и буквы раздельно: в Лабиринте они значат разное
static struct { u8 key[256], arrow[4]; } y3k;
static void y3a_key(const yv_event* e) {
    u8 down = e->type == YV_EV_KEY;
    unsigned k = (unsigned)e->x;
    if (k >= YV_KEY_LEFT && k <= YV_KEY_DOWN) y3k.arrow[k - YV_KEY_LEFT] = down;
    else if (k < 256) y3k.key[k] = down;
}
static void y3a_release(void) { yv_memset(&y3k, 0, sizeof y3k); }

// Рекорд: одно число в файле, 0 - его ещё нет.
static u32 y3a_load(const char* file) { u32 v = 0; return yv_fs_read(file, &v, sizeof v) == (long)sizeof v ? v : 0; }
static void y3a_save(const char* file, u32 v) { yv_fs_write(file, &v, sizeof v); }
#endif
