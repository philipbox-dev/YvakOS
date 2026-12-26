// ЫвакОС - Трасса: псевдо-3D гонка по зимней дороге, как на игровых автоматах 80-х.
// Стрелки или WASD: газ, тормоз, руль. Объезжайте грузовики, на обочине снег тормозит.
// Цель - проехать как можно дальше за 60 секунд, лучший пробег запоминается.
#include "yvui.h"

#define W 640
#define H 400
#define SEG_LEN 200              // длина отрезка дороги в условных единицах
#define NSEG 1600
#define DRAW_DIST 150            // сколько отрезков видно вперёд
#define ROAD_W 1800              // полуширина дороги
#define CAM_H 1100
#define CAM_DEPTH 280            // фокус: чем больше, тем уже обзор
#define MAX_SPEED 380            // единиц за кадр
#define NCARS 14
#define RACE_MS 60000

typedef struct { int curve, y; } seg;
typedef struct { int z, x, speed; u32 color; } car;

static u32 px[W * H];
static seg road[NSEG];
static car cars[NCARS];
static int pos, speed, playerX;      // playerX: -1024..1024 поперёк дороги
static int crashT;
static u64 startMs, distance, best;
static int over;

static void build(void) {
    int y = 0, curve = 0, hill = 0;
    for (int i = 0; i < NSEG; ++i) {
        // Каждые 60 отрезков новый участок: поворот туда или сюда, подъём или спуск.
        if (i % 60 == 0) {
            int r = (int)(yg_rand() % 5);
            curve = r == 0 ? -4 : r == 1 ? 4 : r == 2 ? -2 : r == 3 ? 2 : 0;
            hill = (int)(yg_rand() % 5) - 2;
            if (i < 60) { curve = 0; hill = 0; }
        }
        // Холм по синусу: плавный, без ступенек.
        y += hill * yg_sin((i % 60) * 512 / 60) / 300;
        road[i].curve = curve;
        road[i].y = y;
    }
    // Последний участок сводим к нулю, чтобы трасса замкнулась без скачка.
    for (int i = NSEG - 60; i < NSEG; ++i) road[i].y = road[i].y * (NSEG - i) / 60;
    for (int i = 0; i < NCARS; ++i) {
        static const u32 COLS[4] = { 0x2F6B3A, 0x3F4E8C, 0x8A6E2A, 0x6A2E2E };
        cars[i].z = (i * NSEG / NCARS + 20) * SEG_LEN;
        cars[i].x = ((int)(yg_rand() % 3) - 1) * 600;
        cars[i].speed = 90 + (int)(yg_rand() % 100);
        cars[i].color = COLS[i & 3];
    }
}

static void reset(void) {
    yg_seed ^= (u32)yv_ticks_ms() * 2654435761u;
    build();
    pos = 0; speed = 0; playerX = 0; crashT = 0; distance = 0; over = 0;
    startMs = yv_ticks_ms();
}

// Трапеция отрезка дороги между двумя спроецированными краями.
static void quad(yg_fb* f, int x1, int y1, int w1, int x2, int y2, int w2, u32 c) {
    if (y2 >= y1) return;
    for (int y = yg_max(y2, 0); y < yg_min(y1, H); ++y) {
        int t = (y - y2) * 256 / (y1 - y2);
        int cx = x2 + (x1 - x2) * t / 256, w = w2 + (w1 - w2) * t / 256;
        yg_rect(f, cx - w, y, 2 * w, 1, c);
    }
}

// Берёзка у дороги: ствол с чёрными пятнами и снежная крона.
static void birch(yg_fb* f, int x, int y, int s) {
    if (s < 2) return;
    int h = s * 9, w = yg_max(1, s / 2);
    yg_rect(f, x - w / 2, y - h, w, h, 0xE8E4D6);
    for (int k = 1; k < 5; ++k) yg_rect(f, x - w / 2, y - h * k / 5, w, yg_max(1, s / 4), 0x2A2A2A);
    yg_circle(f, x, y - h, s * 2, 0x55624A, 1);
    yg_circle(f, x - s / 2, y - h - s / 2, s, 0xF4F6F8, 1);
}

// Грузовик сзади: кузов, кабина, огни.
static void truck(yg_fb* f, int x, int y, int s, u32 c) {
    int w = s * 7, h = s * 6;
    if (w < 2) return;
    yg_rect(f, x - w / 2, y - h, w, h, c);
    yg_rect(f, x - w / 2, y - h, w, yg_max(1, h / 6), yg_mix(c, 0xFFFFFF, 60));
    yg_rect(f, x - w / 2 + 1, y - h / 5, yg_max(1, w / 6), yg_max(1, h / 10), 0xFF3B2E);
    yg_rect(f, x + w / 2 - 1 - yg_max(1, w / 6), y - h / 5, yg_max(1, w / 6), yg_max(1, h / 10), 0xFF3B2E);
    yg_rect(f, x - w / 2, y, w, yg_max(1, s / 2), 0x111111);
}

static void render(void) {
    yg_fb f; yg_fb_init(&f, px, W, H, 0);
    yg_vgrad(&f, 0, H / 2 + 20, 0x2B3550, 0xC79A78);      // зимний закат
    // Лес на горизонте сдвигается на поворотах.
    static int sky;
    sky += road[(pos / SEG_LEN) % NSEG].curve * speed / 200;
    for (int x = 0; x < W; x += 4) {
        int h = 18 + (yg_sin((x + sky / 4) * 7) >> 11) + (yg_sin((x + sky / 4) * 3 + 100) >> 12);
        yg_rect(&f, x, H / 2 + 20 - h, 4, h, 0x1E2A2A);
    }
    yg_rect(&f, 0, H / 2 + 20, W, H / 2 - 20, 0xE6EBF0);
    int base = pos / SEG_LEN, camY = CAM_H + road[base % NSEG].y;
    int dx = 0, x = 0, maxY = H;
    static int sx[DRAW_DIST], sy[DRAW_DIST], sw[DRAW_DIST];
    for (int n = 0; n < DRAW_DIST; ++n) {
        int i = (base + n) % NSEG;
        int z = (n + 1) * SEG_LEN - pos % SEG_LEN;
        // Поворот накапливается: каждый следующий отрезок смещён больше.
        x += dx; dx += road[i].curve;
        int scale = CAM_DEPTH * 256 / yg_max(z, 1);
        int px_ = W / 2 + (x - playerX * ROAD_W / 1024) * scale / 256;
        int py = H / 2 + 20 + (camY - road[i].y) * scale / 256 / 2;
        int pw = ROAD_W * scale / 256;
        sx[n] = px_; sy[n] = py; sw[n] = pw;
        if (n == 0 || py >= maxY) continue;
        int alt = ((base + n) / 3) & 1;
        quad(&f, sx[n - 1], sy[n - 1], sw[n - 1] * 6 / 5, px_, py, pw * 6 / 5, alt ? 0xDCE2E8 : 0xF2F5F8);    // обочина
        quad(&f, sx[n - 1], sy[n - 1], sw[n - 1], px_, py, pw, alt ? 0x5A5E66 : 0x62666E);                    // асфальт
        if (alt) quad(&f, sx[n - 1], sy[n - 1], sw[n - 1] / 40 + 1, px_, py, pw / 40 + 1, 0xE8E4D6);           // разметка
        maxY = py;
    }
    // Берёзы и грузовики от дальних к ближним, иначе дальние перекроют ближних.
    for (int n = DRAW_DIST - 1; n > 0; --n) {
        int i = (base + n) % NSEG;
        if (sy[n] > H || sw[n] < 1) continue;
        int s = sw[n] / 26;           // берёзы и грузовики крупнее, иначе их не разглядеть
        if (i % 4 == 0) { birch(&f, sx[n] - sw[n] * 7 / 5, sy[n], s); birch(&f, sx[n] + sw[n] * 8 / 5, sy[n], s); }
        for (int c = 0; c < NCARS; ++c)
            if (cars[c].z / SEG_LEN % NSEG == i)
                truck(&f, sx[n] + cars[c].x * sw[n] / ROAD_W, sy[n], s * 2, cars[c].color);
    }
    // Своя машина: красная, снизу по центру. Покачивается при ударе.
    int shake = crashT ? (yg_sin(crashT * 80) >> 12) : 0;
    int cx = W / 2 + shake, cy = H - 20;
    yg_rect(&f, cx - 54, cy - 34, 108, 30, 0xC1121F);
    yg_rect(&f, cx - 38, cy - 56, 76, 24, 0x9A0E18);
    yg_rect(&f, cx - 30, cy - 52, 60, 14, 0x23324A);
    yg_rect(&f, cx - 50, cy - 26, 14, 6, 0xFFD76B);
    yg_rect(&f, cx + 36, cy - 26, 14, 6, 0xFFD76B);
    yg_rect(&f, cx - 58, cy - 6, 22, 12, 0x111111);
    yg_rect(&f, cx + 36, cy - 6, 22, 12, 0x111111);
    // Спидометр.
    int sp = speed * 180 / MAX_SPEED;
    yg_blend_rect(&f, 10, H - 40, 150, 30, 0x000000, 140);
    yg_rect(&f, 16, H - 30, sp * 138 / 180, 10, sp > 150 ? 0xF2B229 : 0x5BD497);
    yu_bar(&f);
    if (over) yu_dialog(&f, 380, 130);
    yg_present(&f);
}

static void step(void) {
    if (yu_held_up()) speed += 4; else speed -= 2;
    if (yu_held_down()) speed -= 9;
    // Руль работает сильнее на скорости, на поворотах дорогу уносит наружу.
    int steer = 12 + speed / 20;
    if (yu_held_left()) playerX -= steer;
    if (yu_held_right()) playerX += steer;
    playerX -= road[(pos / SEG_LEN) % NSEG].curve * speed / 90;
    if (playerX < -1024 || playerX > 1024) { if (speed > MAX_SPEED / 3) speed -= 10; }   // снег на обочине
    playerX = yg_clamp(playerX, -1700, 1700);
    speed = yg_clamp(speed, 0, MAX_SPEED);
    pos += speed;
    distance += (u64)speed;
    if (pos >= NSEG * SEG_LEN) pos -= NSEG * SEG_LEN;
    for (int c = 0; c < NCARS; ++c) {
        cars[c].z = (cars[c].z + cars[c].speed) % (NSEG * SEG_LEN);
        int dz = cars[c].z - pos;
        if (dz < 0) dz += NSEG * SEG_LEN;
        int myX = playerX * ROAD_W / 1024;
        if (dz < SEG_LEN && yg_abs(cars[c].x - myX) < 520 && speed > cars[c].speed) {
            speed = cars[c].speed / 2;
            crashT = 30;
        }
    }
    if (crashT) --crashT;
}

__attribute__((section(".text.start"))) void _start(void) {
    yv_canvas(W, H);
    yv_title("Трасса");
    best = yu_best_load("trassa.rec");
    reset();
    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            yu_key_event(&e);
            if (e.type == YV_EV_KEY && over && (e.code == YV_KEY_ENTER || e.code == ' ')) reset();
        }
        u64 left = 0, el = yv_ticks_ms() - startMs;
        if (!over) {
            step();
            if (el >= RACE_MS) {
                over = 1;
                if (distance / 1000 > best) { best = distance / 1000; yu_best_save("trassa.rec", (u32)best); }
            }
        }
        left = over ? 0 : (RACE_MS - el) / 1000;
        render();
        char right[64] = "";
        yu_catn(right, (u32)(distance / 1000)); yu_cat(right, " м   ");
        yu_catn(right, (u32)left); yu_cat(right, " с");
        if (best) { yu_cat(right, "  рекорд "); yu_catn(right, (u32)best); yu_cat(right, " м"); }
        yu_bar_text(W, "стрелки/WASD", right);
        char sp[24] = ""; yu_catn(sp, (u32)(speed * 180 / MAX_SPEED)); yu_cat(sp, " км/ч");
        yv_text(170, H - 36, sp, YU_PAPER);
        if (over) {
            yg_fb f; yg_fb_init(&f, px, W, H, 0);
            yu_dialog_line(&f, 130, 0, "ФИНИШ", YU_GOLD);
            char line[48] = "Проехали "; yu_catn(line, (u32)(distance / 1000)); yu_cat(line, " м");
            yu_dialog_line(&f, 130, 1, line, YU_PAPER);
            yu_dialog_line(&f, 130, 2, "Enter - ещё заезд", YU_DIM);
        }
        yv_flush();
        yv_wait();
    }
}
