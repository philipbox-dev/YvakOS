// ЫвакОС - Сапёр. Клик - открыть клетку, правая кнопка или F - флажок. Открой все
// безопасные. Первый ход всегда безопасный, поле каждый раз новое (yv_random32).
#include "yvui.h"

#define GW 16
#define GH 12
#define MINES 28
#define MAX_W 1920
#define MAX_H 1200

static int CELL = 26, OX = 16, OY = 50, W = 640, H = 400;
static u32* fbpx;
static u64 startMs, endMs;
static unsigned seed = 1234u;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return (seed >> 16) & 0x7fff; }

static signed char mine[GH][GW];
static signed char around[GH][GW];
static signed char shown[GH][GW];
static signed char flag[GH][GW];
static int flagMode = 0, over = 0, win = 0, started = 0;

static void reset(void) {
    for (int r = 0; r < GH; ++r) for (int c = 0; c < GW; ++c) {
        mine[r][c] = around[r][c] = shown[r][c] = flag[r][c] = 0;
    }
    over = win = 0; started = 0; startMs = endMs = 0;
}

// Мины ставятся при первом ходе, не ближе одной клетки к нему.
static void plant(int r0, int c0) {
    seed = yv_random32() | 1;
    int placed = 0;
    while (placed < MINES) {
        int r = rnd() % GH, c = rnd() % GW;
        if (r >= r0 - 1 && r <= r0 + 1 && c >= c0 - 1 && c <= c0 + 1) continue;
        if (!mine[r][c]) { mine[r][c] = 1; ++placed; }
    }
    for (int r = 0; r < GH; ++r) for (int c = 0; c < GW; ++c) {
        int n = 0;
        for (int dr = -1; dr <= 1; ++dr) for (int dc = -1; dc <= 1; ++dc) {
            int rr = r + dr, cc = c + dc;
            if (rr >= 0 && rr < GH && cc >= 0 && cc < GW && mine[rr][cc]) ++n;
        }
        around[r][c] = n;
    }
    started = 1;
    startMs = yv_ticks_ms();
}

static void reveal(int r, int c) {
    if (r < 0 || r >= GH || c < 0 || c >= GW) return;
    if (shown[r][c] || flag[r][c]) return;
    shown[r][c] = 1;
    if (around[r][c] == 0 && !mine[r][c])
        for (int dr = -1; dr <= 1; ++dr) for (int dc = -1; dc <= 1; ++dc)
            reveal(r + dr, c + dc);
}

static void checkWin(void) {
    for (int r = 0; r < GH; ++r) for (int c = 0; c < GW; ++c)
        if (!mine[r][c] && !shown[r][c]) return;
    win = 1;
}

static void layout(void) {
    int cw = (W - 32) / GW, ch = (H - YU_BAR_H - 24) / GH;
    CELL = cw < ch ? cw : ch;
    if (CELL < 14) CELL = 14;
    OX = (W - CELL * GW) / 2;
    OY = YU_BAR_H + (H - YU_BAR_H - CELL * GH) / 2;
}

static void drawCell(yg_fb* f, int r, int c) {
    int x = OX + c * CELL + 1, y = OY + r * CELL + 1, s = CELL - 2, rad = CELL / 5;
    int open = shown[r][c] || (over && mine[r][c]);
    if (!open) {
        yu_round_rect(f, x, y, s, s, rad, 0x3A4C6B, 256);
        yu_round_rect(f, x, y, s, s / 2, rad, 0xFFFFFF, 18);
        if (flag[r][c]) {
            int fx = x + s / 3, fy = y + s / 5;
            yg_rect(f, fx, fy, 2, s * 3 / 5, 0xE7E0D0);
            int fh = s / 3;                                   // треугольный флажок вправо
            for (int i = 0; i < fh; ++i) yg_rect(f, fx + 2, fy + i, (i < fh / 2 ? i : fh - i) * 2 + 2, 1, 0xE5484D);
        }
        return;
    }
    u32 bg = mine[r][c] ? 0xB8323A : 0x232B3A;
    yu_round_rect(f, x, y, s, s, rad, bg, 256);
    if (mine[r][c]) {
        yg_circle(f, x + s / 2, y + s / 2, s / 4, 0x10131A, 1);
        yg_circle(f, x + s / 2 - s / 12, y + s / 2 - s / 12, s / 14 + 1, 0x8C96A8, 1);
    }
}

__attribute__((section(".text.start"))) void _start(void) {
    yv_title("Сапёр");
    fbpx = (u32*)yv_grow((u64)MAX_W * MAX_H * 4);
    if (!fbpx) yv_exit();
    u64 ws = yv_window_size();
    W = (int)(ws >> 32); H = (int)(ws & 0xFFFFFFFF);
    if (W < 320) W = 320; if (W > MAX_W) W = MAX_W;
    if (H < 260) H = 260; if (H > MAX_H) H = MAX_H;
    yv_canvas(W, H);
    layout();
    reset();
    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            if (e.type == YV_EV_RESIZE) {
                W = e.x < 320 ? 320 : e.x > MAX_W ? MAX_W : e.x;
                H = e.y < 260 ? 260 : e.y > MAX_H ? MAX_H : e.y;
                yv_canvas(W, H); layout();
            }
            if (e.type == YV_EV_KEY) {
                if (e.x == 'f') flagMode = !flagMode;
                if ((e.code == YV_KEY_SPACE || yv_restart(e.code)) && (over || win)) reset();
            }
            if (e.type == YV_EV_CLICK && !over && !win) {
                int c = (e.x - OX) / CELL, r = (e.y - OY) / CELL;
                if (e.x >= OX && e.y >= OY && r >= 0 && r < GH && c >= 0 && c < GW) {
                    // Правая кнопка (code 2) - всегда флажок, левая - по режиму.
                    if (flagMode || e.code == 2) { if (!shown[r][c]) flag[r][c] = !flag[r][c]; }
                    else if (!flag[r][c]) {
                        if (!started) plant(r, c);
                        if (mine[r][c]) { over = 1; endMs = yv_ticks_ms(); }
                        else { reveal(r, c); checkWin(); if (win) endMs = yv_ticks_ms(); }
                    }
                }
            }
        }

        yg_fb f; yg_fb_init(&f, fbpx, W, H, 0);
        yg_vgrad(&f, 0, H, 0x1A2130, 0x10141D);
        yu_bar(&f);
        for (int r = 0; r < GH; ++r) for (int c = 0; c < GW; ++c) drawCell(&f, r, c);
        int dlgH = 110;
        if (over || win) yu_dialog(&f, 340, dlgH);
        yv_blit(fbpx, W, H, 0, 0);

        static const unsigned nc[9] = { 0, 0x6CA8FF, 0x5BD497, 0xFF7A6B, 0xC18CFF, 0xF2B229, 0x4FD1D9, 0xE7E0D0, 0xFFFFFF };
        u32 ns = YV_STYLE(CELL * 3 / 5 < 12 ? 12 : CELL * 3 / 5, YV_W_BOLD);
        for (int r = 0; r < GH; ++r)
            for (int c = 0; c < GW; ++c)
                if (shown[r][c] && !mine[r][c] && around[r][c] && !(over || win)) {
                    char t[2] = { (char)('0' + around[r][c]), 0 };
                    yv_text_ex(OX + c * CELL + (CELL - yv_text_width_ex(t, ns)) / 2, OY + r * CELL + (CELL - CELL * 9 / 10) / 2, t, nc[(int)around[r][c]], ns);
                }
        int flags = 0;
        for (int r = 0; r < GH; ++r) for (int c = 0; c < GW; ++c) flags += flag[r][c];
        u64 secs = started ? ((endMs ? endMs : yv_ticks_ms()) - startMs) / 1000 : 0;
        char right[48]; right[0] = 0;
        yu_cat(right, "мин "); yu_catn(right, (u32)(MINES - flags)); yu_cat(right, "   время "); yu_catn(right, (u32)secs);
        yu_bar_text(W, flagMode ? "Сапёр · флажки" : "Сапёр", right);
        if (over) { yu_dialog_line(&f, dlgH, 0, "Бах!", 0xFF7A6B); yu_dialog_line(&f, dlgH, 2, "Пробел - новое поле", 0xB8C0CF); }
        if (win)  { yu_dialog_line(&f, dlgH, 0, "Поле чистое", 0x5BD497); yu_dialog_line(&f, dlgH, 2, "Пробел - ещё раз", 0xB8C0CF); }
        yv_flush();
        yv_wait();
    }
}
