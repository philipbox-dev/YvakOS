// ЫвакОС - Лабиринт НИИ: 3D-коридоры рейкастингом в целых числах.
// W/S или стрелки - идти, A/D - поворот, Q/E - шаг вбок, M - карта, R - новый лабиринт.
// Найдите красную дверь "ВЫХОД". Каждый раз лабиринт новый, лучшее время запоминается.
#include "yvui.h"

#define W 640
#define H 400
#define MAP 21                    // нечётный: стены между клетками
#define FOV_PLANE 10813           // 0.66 в формате 2.14 - поле зрения около 66 градусов
#define MOVE_STEP 5000            // шаг за кадр в 16.16 (доля клетки)
#define TURN_STEP 10              // поворот за кадр, из 1024

static u32 px[W * H];
static unsigned char map[MAP][MAP];   // 0 - пусто, 1 - стена, 2 - выход
static int posX, posY;                // 16.16, в клетках
static int ang;                       // 0..1023
static int showMap = 1;
static u64 startMs, bestMs;
static int won;

// Лабиринт обходом в глубину со своим стеком: каждая клетка достижима ровно одним путём.
static void generate(void) {
    static int stx[MAP * MAP], sty[MAP * MAP];
    for (int y = 0; y < MAP; ++y) for (int x = 0; x < MAP; ++x) map[y][x] = 1;
    int sp = 0;
    stx[sp] = 1; sty[sp] = 1; ++sp; map[1][1] = 0;
    while (sp) {
        int cx = stx[sp - 1], cy = sty[sp - 1];
        int dirs[4] = { 0, 1, 2, 3 };
        for (int i = 3; i > 0; --i) { int j = (int)(yg_rand() % (u32)(i + 1)); int t = dirs[i]; dirs[i] = dirs[j]; dirs[j] = t; }
        int moved = 0;
        for (int k = 0; k < 4; ++k) {
            static const int DX[4] = { 2, -2, 0, 0 }, DY[4] = { 0, 0, 2, -2 };
            int nx = cx + DX[dirs[k]], ny = cy + DY[dirs[k]];
            if (nx <= 0 || ny <= 0 || nx >= MAP - 1 || ny >= MAP - 1 || !map[ny][nx]) continue;
            map[cy + DY[dirs[k]] / 2][cx + DX[dirs[k]] / 2] = 0;
            map[ny][nx] = 0;
            stx[sp] = nx; sty[sp] = ny; ++sp;
            moved = 1;
            break;
        }
        if (!moved) --sp;
    }
    // Выход - в стене напротив входа, рядом с дальней клеткой.
    map[MAP - 2][MAP - 1] = 2;
    map[MAP - 2][MAP - 2] = 0;
    posX = (1 << 16) + (1 << 15); posY = (1 << 16) + (1 << 15);
    ang = map[1][2] ? 256 : 0;      // смотрим в открытый проход, а не в стену
    won = 0;
    startMs = yv_ticks_ms();
}

static int solidAt(int x16, int y16) {
    int cx = x16 >> 16, cy = y16 >> 16;
    if (cx < 0 || cy < 0 || cx >= MAP || cy >= MAP) return 1;
    return map[cy][cx];
}

// Шаг с проверкой стены по каждой оси отдельно: вдоль стены можно скользить.
static void walk(int dx, int dy) {
    const int R = 13000;   // радиус игрока, чтобы не тереться носом о стену
    int nx = posX + dx, ny = posY + dy;
    int c = solidAt(nx + (dx > 0 ? R : -R), posY);
    if (!c) posX = nx; else if (c == 2) won = 1;
    c = solidAt(posX, ny + (dy > 0 ? R : -R));
    if (!c) posY = ny; else if (c == 2) won = 1;
}

// Цвет стены НИИ: внизу масляная зелёная краска, сверху побелка, между ними красная отбивка.
static u32 wallColor(int tx, int ty, int side, int kind) {
    u32 c;
    if (kind == 2) {
        c = 0xA0201A;
        if (ty > 150 && ty < 186 && tx > 40 && tx < 216) c = 0xF2E6C9;      // табличка
        if (tx < 12 || tx > 244) c = 0x5A2A18;                             // косяк
    } else if (ty > 132) c = (tx & 63) == 0 ? 0x3F5A47 : 0x5E7F68;
    else if (ty > 124) c = 0x8E2A1E;
    else c = ((tx + ty * 3) & 31) == 0 ? 0xCFCAB8 : 0xE8E4D6;
    return side ? yg_shade(c, 200) : c;
}

static void render(void) {
    yg_fb f; yg_fb_init(&f, px, W, H, 0);
    yg_vgrad(&f, 0, H / 2, 0xB9B4A2, 0x8E897A);       // потолок
    yg_vgrad(&f, H / 2, H / 2, 0x5A3E2A, 0x2E2018);   // пол, крашеные доски
    int dirX = yg_cos(ang), dirY = yg_sin(ang);              // 2.14
    int planeX = (int)(-(long long)dirY * FOV_PLANE >> 14), planeY = (int)((long long)dirX * FOV_PLANE >> 14);
    for (int x = 0; x < W; ++x) {
        int camX = (2 * x * YG_ONE) / W - YG_ONE;
        int rx = dirX + (int)((long long)planeX * camX >> 14), ry = dirY + (int)((long long)planeY * camX >> 14);
        int mapX = posX >> 16, mapY = posY >> 16;
        // 1/|r| в 16.16. Луч ровно вдоль оси - условная бесконечность.
        long long ddx = rx ? ((long long)YG_ONE << 16) / yg_abs(rx) : (1LL << 40);
        long long ddy = ry ? ((long long)YG_ONE << 16) / yg_abs(ry) : (1LL << 40);
        int stepX = rx < 0 ? -1 : 1, stepY = ry < 0 ? -1 : 1;
        long long fx = posX & 0xFFFF, fy = posY & 0xFFFF;
        long long sdx = rx < 0 ? (fx * ddx) >> 16 : ((65536 - fx) * ddx) >> 16;
        long long sdy = ry < 0 ? (fy * ddy) >> 16 : ((65536 - fy) * ddy) >> 16;
        int side = 0, kind = 0;
        for (int guard = 0; guard < 64; ++guard) {
            if (sdx < sdy) { sdx += ddx; mapX += stepX; side = 0; }
            else { sdy += ddy; mapY += stepY; side = 1; }
            if (mapX < 0 || mapY < 0 || mapX >= MAP || mapY >= MAP) { kind = 1; break; }
            if ((kind = map[mapY][mapX])) break;
        }
        long long dist = side ? sdy - ddy : sdx - ddx;     // 16.16, по перпендикуляру к экрану
        if (dist < 1024) dist = 1024;
        int lineH = (int)(((long long)H << 16) / dist);
        int y0 = H / 2 - lineH / 2, y1 = y0 + lineH;
        // Где на стене попал луч: дробная часть координаты вдоль стены, 0..255.
        long long hit = side ? posX + ((dist * rx) >> 14) : posY + ((dist * ry) >> 14);
        int tx = (int)((hit & 0xFFFF) >> 8);
        // Туман: дальние стены темнее, так глубина читается без текстур.
        int fog = 256 - (int)(dist >> 13);
        if (fog < 60) fog = 60;
        for (int y = yg_max(y0, 0); y < yg_min(y1, H); ++y) {
            int ty = (int)(((long long)(y - y0) << 8) / (lineH ? lineH : 1));
            px[y * W + x] = yg_shade(wallColor(tx, ty, side, kind), fog);
        }
    }
    if (showMap) {
        const int S = 6, ox = W - MAP * S - 10, oy = YU_BAR_H + 8;
        yg_blend_rect(&f, ox - 4, oy - 4, MAP * S + 8, MAP * S + 8, 0x000000, 150);
        for (int y = 0; y < MAP; ++y)
            for (int x = 0; x < MAP; ++x)
                if (map[y][x]) yg_rect(&f, ox + x * S, oy + y * S, S, S, map[y][x] == 2 ? 0xC1121F : 0x5E7F68);
        int mx = ox + (int)(((long long)posX * S) >> 16), my = oy + (int)(((long long)posY * S) >> 16);
        yg_circle(&f, mx, my, 2, YU_GOLD, 1);
        yg_line(&f, mx, my, mx + (dirX * 8 >> 14), my + (dirY * 8 >> 14), YU_GOLD);
    }
    yu_bar(&f);
    if (won) yu_dialog(&f, 360, 130);
    yg_present(&f);
}

static void fmtTime(char* out, u64 ms) {
    out[0] = 0;
    yu_catn(out, (u32)(ms / 1000));
    yu_cat(out, ",");
    yu_catn(out, (u32)(ms / 100 % 10));
    yu_cat(out, " с");
}

__attribute__((section(".text.start"))) void _start(void) {
    yv_canvas(W, H);
    yv_title("Лабиринт НИИ");
    yg_seed ^= (u32)yv_ticks_ms() * 2654435761u;
    bestMs = yu_best_load("labirint.rec");
    generate();
    u64 winMs = 0;
    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            yu_key_event(&e);
            if (e.type == YV_EV_KEY) {
                if (e.x == 'm') showMap = !showMap;
                if (e.x == 'r' || (won && (e.code == YV_KEY_ENTER || e.code == ' '))) generate();
            }
        }
        if (!won) {
            if (yu_held_left()) ang -= TURN_STEP;
            if (yu_held_right()) ang += TURN_STEP;
            ang &= 1023;
            int fx = (int)((long long)yg_cos(ang) * MOVE_STEP >> 14), fy = (int)((long long)yg_sin(ang) * MOVE_STEP >> 14);
            if (yu_held_up()) walk(fx, fy);
            if (yu_held_down()) walk(-fx, -fy);
            if (yu_held('q')) walk(fy, -fx);
            if (yu_held('e')) walk(-fy, fx);
            if (won) {
                winMs = yv_ticks_ms() - startMs;
                if (!bestMs || winMs < bestMs) { bestMs = winMs; yu_best_save("labirint.rec", (u32)bestMs); }
            }
        }
        render();
        char right[64] = "", t[24];
        fmtTime(t, won ? winMs : yv_ticks_ms() - startMs);
        yu_cat(right, "Время "); yu_cat(right, t);
        if (bestMs) { fmtTime(t, bestMs); yu_cat(right, "  рекорд "); yu_cat(right, t); }
        yu_bar_text(W, "M карта  R заново", right);
        if (won) {
            yg_fb f; yg_fb_init(&f, px, W, H, 0);
            yu_dialog_line(&f, 130, 0, "ВЫХОД НАЙДЕН", YU_GOLD);
            fmtTime(t, winMs);
            char line[48] = "За "; yu_cat(line, t);
            yu_dialog_line(&f, 130, 1, line, YU_PAPER);
            yu_dialog_line(&f, 130, 2, "Enter - новый лабиринт", YU_DIM);
        }
        yv_flush();
        yv_wait();
    }
}
