// ЫвакОС - общий вид игр кольца 3: одна палитра, плашка сверху, табло счёта,
// окно паузы и конца игры, рекорд на диске. Рисует в кадр yvgfx, текст - yv_text
// поверх кадра после yv_blit (у программ свой шрифт не нужен, есть системный).
#ifndef YVUI_H
#define YVUI_H
#include "yvgfx.h"

// Палитра Ывак Inc.: ночь, кумач, латунь, бумага. Акцент берётся из темы стола (yu_accent).
#define YU_NIGHT  0x141924
#define YU_PANEL  0x1E2533
#define YU_RED    0xC1121F
#define YU_GOLD   0xF2B229
#define YU_PAPER  0xEFE6D3
#define YU_DIM    0x8C96A8
#define YU_GREEN  0x5BD497

#define YU_BAR_H  34
#define YU_CW     13            // ширина буквы системного шрифта программ
#define YU_CH     21
#define YU_RADIUS 12

// ---- Формы со сглаженными краями ----
// Покрытие угла скругления: 0..256 для точки (px, py) относительно центра дуги.
static inline int yu_corner_cov(int dx2, int r) {
    // dx2 - квадрат расстояния в 1/16 точки; плавный край шириной в точку.
    int r16 = r * 16, d = (int)yg_isqrt((u64)dx2);
    if (d <= r16 - 8) return 256;
    if (d >= r16 + 8) return 0;
    return (r16 + 8 - d) * 16;
}
// Прямоугольник со скруглёнными углами, alpha 0..256 (256 - непрозрачный).
static inline void yu_round_rect(yg_fb* f, int x, int y, int w, int h, int r, u32 c, int alpha) {
    // Расчётные координаты в точки буфера: скругление считается уже в настоящем размере.
    if (f->s != 256 || f->ox || f->oy) {
        int x0 = yg_tx(f, x), y0 = yg_ty(f, y), x1 = yg_tx(f, x + w), y1 = yg_ty(f, y + h);
        if (w > 0 && x1 <= x0) x1 = x0 + 1;
        if (h > 0 && y1 <= y0) y1 = y0 + 1;
        x = x0; y = y0; w = x1 - x0; h = y1 - y0; r = yg_tl(f, r);
    }
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    for (int yy = 0; yy < h; ++yy) {
        int py = y + yy;
        if ((unsigned)py >= (unsigned)f->rh) continue;
        u32* row = f->px + py * f->rw;
        for (int xx = 0; xx < w; ++xx) {
            int px = x + xx;
            if ((unsigned)px >= (unsigned)f->rw) continue;
            int cov = 256;
            int cx = xx < r ? r : xx >= w - r ? w - r - 1 : -1;
            int cy = yy < r ? r : yy >= h - r ? h - r - 1 : -1;
            if (cx >= 0 && cy >= 0) {
                int ddx = (xx - cx) * 16 + (xx < cx ? 8 : -8), ddy = (yy - cy) * 16 + (yy < cy ? 8 : -8);
                cov = yu_corner_cov(ddx * ddx + ddy * ddy, r);
                if (!cov) continue;
            }
            row[px] = yg_mix(row[px], c, cov * alpha >> 8);
        }
    }
}
// Мягкая тень под карточкой: несколько полупрозрачных слоёв со сдвигом вниз.
static inline void yu_shadow(yg_fb* f, int x, int y, int w, int h, int r) {
    for (int i = 6; i >= 1; --i) yu_round_rect(f, x - i, y - i + 4, w + i * 2, h + i * 2, r + i, 0x000000, 14);
}
// Карточка: тень, тело, тонкая светлая кромка сверху (как у стекла стола).
static inline void yu_card(yg_fb* f, int x, int y, int w, int h, u32 body) {
    yu_shadow(f, x, y, w, h, YU_RADIUS);
    yu_round_rect(f, x, y, w, h, YU_RADIUS, 0xFFFFFF, 30);
    yu_round_rect(f, x + 1, y + 1, w - 2, h - 2, YU_RADIUS - 1, body, 256);
    yu_round_rect(f, x + YU_RADIUS, y + 1, w - YU_RADIUS * 2, 1, 0, 0xFFFFFF, 34);   // блик по кромке
}
// Пилюля для счёта и кнопок.
static inline void yu_pill(yg_fb* f, int x, int y, int w, int h, u32 c, int alpha) { yu_round_rect(f, x, y, w, h, h / 2, c, alpha); }

// Цвет акцента стола: программа подстраивается под выбранную тему.
static inline u32 yu_accent(void) {
    static u32 acc = 0; static int got = 0;
    if (!got) { yv_theme_info t; acc = yv_theme(&t) == 0 ? t.accent : YU_RED; got = 1; }
    return acc;
}

// Плашка сверху: тёмное стекло с тонкой линией акцента. Текст выводит yu_bar_text.
static inline void yu_bar(yg_fb* f) {
    yg_vgrad(f, 0, YU_BAR_H, 0x262F40, 0x1C2230);
    yg_rect(f, 0, YU_BAR_H - 1, f->w, 1, yg_mix(0x1C2230, yu_accent(), 150));
    yg_rect(f, 0, 0, f->w, 1, 0x3A4458);
}
static inline void yu_bar_text(int w, const char* title, const char* right) {
    yv_text_ex(14, 7, title, YU_PAPER, YV_STYLE(15, YV_W_BOLD));
    if (right) yv_text(w - 14 - yv_text_width(right), 7, right, YU_GOLD);
}

// Стеклянная полоса поверх готового кадра (кадр не портится): строки кадра
// копируются, затемняются и выводятся отдельным yv_blit.
static u32 yu_strip_buf[3840 * 48];
static inline void yu_glass_strip(const u32* frame, int w, int h, int y, int sh) {
    if (sh > 48) sh = 48;
    if (w > 3840 || y < 0 || y + sh > h) return;
    for (int yy = 0; yy < sh; ++yy) {
        const u32* src = frame + (y + yy) * w;
        u32* dst = yu_strip_buf + yy * w;
        // Лёгкое размытие по строке (среднее трёх соседей) и затемнение.
        for (int x = 0; x < w; ++x) {
            u32 a = src[x > 1 ? x - 2 : 0], b = src[x], c = src[x + 2 < w ? x + 2 : w - 1];
            u32 m = yg_mix(yg_mix(a, c, 128), b, 110);
            dst[x] = yg_mix(m, 0x0E121A, 165);
        }
    }
    int edge = y == 0 ? sh - 1 : 0;
    for (int x = 0; x < w; ++x) yu_strip_buf[edge * w + x] = yg_mix(yu_strip_buf[edge * w + x], 0xFFFFFF, 40);
    yv_blit(yu_strip_buf, w, sh, 0, y);
}

// Окно посреди кадра (пауза, конец игры): затемнение и карточка со скруглением.
static inline void yu_dialog(yg_fb* f, int cw, int ch) {
    yg_blend_rect(f, 0, 0, f->w, f->h, 0x05070C, 150);
    int x = (f->w - cw) / 2, y = (f->h - ch) / 2;
    yu_card(f, x, y, cw, ch, 0x1E2533);
    yu_pill(f, x + cw / 2 - 28, y + 8, 56, 4, yu_accent(), 256);
}
// Строка по центру карточки диалога: номер строки от верха карточки.
static inline void yu_dialog_line(yg_fb* f, int ch, int row, const char* s, u32 c) {
    // Первая строка - заголовок карточки, крупнее и жирнее.
    u32 st = row == 0 ? YV_STYLE(20, YV_W_BOLD) : 0;
    yv_text_ex((f->w - yv_text_width_ex(s, st)) / 2, (f->h - ch) / 2 + 20 + row * 26 - (row == 0 ? 4 : 0), s, c, st);
}

// Рекорд: файл в корне, как у старых игр. 0 - рекорда ещё нет.
static inline u32 yu_best_load(const char* file) {
    u32 v = 0;
    if (yv_fs_read(file, &v, sizeof v) != (long)sizeof v) return 0;
    return v;
}
static inline void yu_best_save(const char* file, u32 v) { yv_fs_write(file, &v, sizeof v); }

// Склейка "Счёт: 12  Рекорд: 40" без printf.
static inline void yu_cat(char* d, const char* s) { while (*d) ++d; while ((*d++ = *s++)) {} }
static inline void yu_catn(char* d, u32 v) { char t[12]; yv_utoa(v, t); yu_cat(d, t); }

// Удерживаемые клавиши по физическому коду (x у событий клавиш).
static unsigned char yu_keys[256];
static unsigned char yu_arrows[4];
static inline void yu_key_event(const yv_event* e) {
    int down = e->type == YV_EV_KEY;
    if (e->type != YV_EV_KEY && e->type != YV_EV_KEYUP) return;
    unsigned k = (unsigned)e->x;
    if (k >= YV_KEY_LEFT && k <= YV_KEY_DOWN) yu_arrows[k - YV_KEY_LEFT] = (unsigned char)down;
    else if (k < 256) yu_keys[k] = (unsigned char)down;
}
static inline int yu_held(char c) { return yu_keys[(unsigned char)c]; }
static inline int yu_held_left(void)  { return yu_arrows[0] || yu_held('a'); }
static inline int yu_held_right(void) { return yu_arrows[1] || yu_held('d'); }
static inline int yu_held_up(void)    { return yu_arrows[2] || yu_held('w'); }
static inline int yu_held_down(void)  { return yu_arrows[3] || yu_held('s'); }
#endif
