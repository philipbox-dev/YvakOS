// ЫвакОС - "Шестерни 3D": зубчатая передача на верстаке, на движке Ыграни (yv3d.h).
// Мышь с нажатой кнопкой - обойти вокруг, колесо - ближе и дальше, пробел - пауза,
// + и - скорость, цифры - другая передача.
#include "yv3dapp.h"

enum { MOST = 6, SETS = 5 };
#define TOOTH .042f                 // радиус на один зуб, общий: иначе зубья не сойдутся
#define AXIS_Y 1.75f                // высота осей над столом
typedef struct { int n, teeth[MOST]; float dir[MOST]; } Train;
typedef struct { const y3mesh* mesh; y3v at; float r, phase, turn; int teeth; } Gear;

static struct {
    Gear g[SETS][MOST];
    const y3mesh *table, *plate, *legs, *axle, *foot, *grip, *arm, *bolts;
    y3mat metal[4], wood, base, black, steel;
    y3v mid[SETS]; float reach[SETS];
    float yaw, pitch, dist, angle, speed, idle, time;
    int set, paused, drag, mx, my, help;
} S;

// Передачи: зубья и направление от предыдущей шестерни к следующей.
static const Train TRAIN[SETS] = {
    { 2, { 16, 10 }, { 0, .1f } },
    { 2, { 28, 12 }, { 0, .45f } },
    { 3, { 12, 24, 16 }, { 0, .35f, -.45f } },
    { 4, { 14, 22, 10, 18 }, { 0, -.3f, .7f, -.35f } },
    { 5, { 26, 10, 18, 10, 26 }, { 0, .75f, -.4f, .4f, -.75f } },
};
static y3mat mat(u32 color, const y3tex* tex, float uv, float gloss) { y3mat m = { color, tex, uv, gloss, 0, 0 }; return m; }
static void box(y3build* b, float x, float y, float z, float w, float h, float d, float uv) { b->m = y3_move(x, y, z); y3_add_box(b, w, h, d, uv); }

static void build(void) {
    const y3tex* iron = y3_texture(Y3_METAL, 8, 0xD8D4CC, 0xB49A80, 15);
    const y3tex* wood = y3_texture(Y3_WOOD, 9, 0xB98A54, 0x7C552E, 13);
    static const u32 color[4] = { 0xC2261C, 0xE0A83C, 0xB9C0C8, 0x4A7FA0 };
    for (int i = 0; i < 4; ++i) S.metal[i] = mat(color[i], iron, 1, 1);
    S.wood = mat(0xFFFFFF, wood, 1, .15f); S.base = mat(0x3E5A50, iron, 1, .5f); S.black = mat(0x33383E, iron, 1, .5f); S.steel = mat(0xD0D6DC, iron, 1, 1);
    y3build b = y3_new(400, 300);
    box(&b, 0, -.09f, 0, 7.6f, .18f, 3.4f, .33f);
    S.table = y3_done(&b);
    b = y3_new(200, 100);
    for (int i = 0; i < 4; ++i) box(&b, i & 1 ? 3.4f : -3.4f, -1.2f, i & 2 ? 1.4f : -1.4f, .22f, 2.1f, .22f, .5f);
    S.legs = y3_done(&b);
    b = y3_new(300, 300); b.m = y3_mm(y3_move(0, 0, -.32f), y3_rotx(Y3_PI / 2)); y3_add_cyl(&b, .075f, .075f, .95f, 18, 1); S.axle = y3_done(&b);
    b = y3_new(200, 200); box(&b, 0, 0, 0, 1, 1, 1, 1); S.foot = y3_done(&b);      // стойка и плита: тянутся матрицей
    b = y3_new(300, 300); b.m = y3_mm(y3_move(0, .5f, -.5f), y3_rotx(Y3_PI / 2)); y3_add_cyl(&b, .06f, .05f, .42f, 14, 1); S.grip = y3_done(&b);
    b = y3_new(48, 24); box(&b, 0, .25f, -.3f, .1f, .62f, .06f, 1); S.arm = y3_done(&b);
    for (int t = 0; t < SETS; ++t) {
        const Train* tr = &TRAIN[t];
        float x = 0, y = AXIS_Y, x0 = 9, x1 = -9;
        for (int i = 0; i < tr->n; ++i) {
            Gear* g = &S.g[t][i];
            g->teeth = tr->teeth[i]; g->r = TOOTH * (float)g->teeth;
            if (!i) g->turn = 1;
            else {
                const Gear* p = g - 1;
                float d = p->r + g->r;
                x += y3_cos(tr->dir[i]) * d; y += y3_sin(tr->dir[i]) * d;
                g->turn = -p->turn * (float)p->teeth / (float)g->teeth;
                g->phase = y3_gear_phase(p->phase, p->teeth, g->teeth, tr->dir[i]);
            }
            g->at = y3_v(x, y, 0);
            x0 = y3_min(x0, x - g->r); x1 = y3_max(x1, x + g->r);
            b = y3_new(g->teeth * 64 + 400, g->teeth * 32 + 300);
            b.m = y3_move(0, 0, 0);
            y3_add_gear(&b, g->teeth, g->r, .24f, g->teeth > 17 ? 5 : g->teeth > 11 ? 4 : 3);
            g->mesh = y3_done(&b);
        }
        for (int i = 0; i < tr->n; ++i) S.g[t][i].at.x -= (x0 + x1) / 2;       // передачу на середину стола
        S.mid[t] = y3_v(0, AXIS_Y, 0); S.reach[t] = (x1 - x0) / 2;
    }
}
static void choose(int set) { S.set = set; S.dist = 2.4f + S.reach[set] * 1.6f; S.angle = 0; }

static void step(float dt) {
    S.time += dt;
    if (!S.paused) S.angle += S.speed * dt;
    // Полный оборот всей передачи: углы не растут без конца, а зубья не прыгают.
    if (S.angle > 2 * Y3_PI * 5040) S.angle -= 2 * Y3_PI * 5040;
    S.idle += dt;
    if (S.idle > 6 && !S.drag) S.yaw += dt * .12f;                      // никто не трогает - обходим стол сами
    float side = (float)((y3k.arrow[1] || y3k.key['d']) - (y3k.arrow[0] || y3k.key['a'])), up = (float)((y3k.arrow[2] || y3k.key['w']) - (y3k.arrow[3] || y3k.key['s']));
    if (side != 0 || up != 0) S.idle = 0;
    S.yaw -= side * dt * 1.4f; S.pitch = y3_clamp(S.pitch + up * dt, -.1f, 1.35f);
    if (S.yaw > Y3_PI) S.yaw -= 2 * Y3_PI;
    if (S.yaw < -Y3_PI) S.yaw += 2 * Y3_PI;
}
static y3m stretch(float x, float y, float z, float w, float h, float d) { return y3_mm(y3_move(x, y, z), y3_scale(w, h, d)); }
static void scene(int w, int h) {
    y3v look = S.mid[S.set];
    y3cam cam = { { 0, 0, 0 }, S.yaw, -S.pitch, .85f };
    y3v f = y3_cam_forward(&cam);
    cam.pos = y3_sub(look, y3_mul(f, S.dist));
    cam.pos.y = y3_max(cam.pos.y, .15f);
    y3_begin(w, h, &cam);
    y3_sky(0x0B1220, 0x2A3850, 0);
    y3_ambient(0x4A4238, 0x5C7090, .5f);
    y3_sun(y3_v(-.5f, -.8f, .62f), 0xFFE6C0, 2.6f, y3_v(0, 1, 0), 4.6f);
    y3_lamp(y3_v(2.8f, 3.4f, -2.6f), 9, 0x9CC4FF, 5);
    y3_lamp(y3_v(-3.2f, 2.4f, 1.8f), 7, 0xFFB468, 4);
    y3_draw(S.table, y3_move(0, 0, 0), &S.wood); y3_draw(S.legs, y3_move(0, 0, 0), &S.wood);
    const Train* tr = &TRAIN[S.set];
    y3_draw(S.foot, stretch(0, .05f, .44f, S.reach[S.set] * 2 + .4f, .1f, .7f), &S.base);
    for (int i = 0; i < tr->n; ++i) {
        const Gear* g = &S.g[S.set][i];
        y3m m = y3_mm(y3_move(g->at.x, g->at.y, 0), y3_mm(y3_rotx(-Y3_PI / 2), y3_roty(g->phase + S.angle * g->turn)));
        y3_draw(g->mesh, m, &S.metal[i % 4]);
        y3_draw(S.axle, y3_move(g->at.x, g->at.y, 0), &S.steel);
        y3_draw(S.foot, stretch(g->at.x, g->at.y / 2 + .06f, .5f, .2f, g->at.y + .12f, .16f), &S.base);
        if (!i) {                       // рукоятка на ведущей
            y3m c = y3_mm(y3_move(g->at.x, g->at.y, 0), y3_rotz(-(S.angle * g->turn)));
            y3_draw(S.arm, c, &S.black); y3_draw(S.grip, c, &S.metal[1]);
        }
    }
}
static void hud(void) {
    int w = y3g.w, h = y3g.h, m = y3a_px(22);
    u32 big = y3a_font(24, YV_W_BOLD), low = y3a_font(17, YV_W_MEDIUM);
    const Train* tr = &TRAIN[S.set];
    char t[128];
    int k = yv_snprintf(t, sizeof t, "Зубья: %d", tr->teeth[0]);
    for (int i = 1; i < tr->n; ++i) k += yv_snprintf(t + k, sizeof t - (u64)k, " и %d", tr->teeth[i]);
    y3a_text(m, m, t, 0xFFE9BE, big, Y3A_LEFT);
    int ratio = tr->teeth[tr->n - 1] * 100 / tr->teeth[0];
    yv_snprintf(t, sizeof t, "Передаточное число %d,%02d", ratio / 100, ratio % 100);
    y3a_text(m, m + y3a_px(34), t, 0xFFFFFF, low, Y3A_LEFT);
    yv_snprintf(t, sizeof t, "%d кадров/с, треугольников %d", y3a.fps, y3g.drawn);
    y3a_text(w - m, m, t, 0xB8C4D8, low, Y3A_RIGHT);
    if (S.help) y3a_text(w / 2, h - m - y3a_px(20), "Мышь: обойти, колесо: ближе, 1-5: передача, + и -: скорость, пробел: пауза, H: убрать", 0xD8E0EC, low, Y3A_CENTER);
}
static void events(void) {
    yv_event e;
    while (yv_poll(&e)) {
        if (e.type == YV_EV_CLOSE) yv_exit();
        if (e.type == YV_EV_KEY || e.type == YV_EV_KEYUP) y3a_key(&e);
        if (e.type == YV_EV_MOUSE) {
            if (e.code & 1) {
                if (S.drag) { S.yaw += (float)(e.x - S.mx) * .008f; S.pitch = y3_clamp(S.pitch + (float)(e.y - S.my) * .006f, -.1f, 1.35f); }
                S.drag = 1; S.mx = e.x; S.my = e.y; S.idle = 0;
            } else S.drag = 0;
        }
        if (e.type == YV_EV_WHEEL) { S.dist = y3_clamp(S.dist * (1 - (float)e.x * .08f), 1.6f, 11); S.idle = 0; }
        if (e.type != YV_EV_KEY) continue;
        if (e.code == ' ') S.paused = !S.paused;
        if (e.code == '+' || e.code == '=') S.speed = y3_min(S.speed + .4f, 6);
        if (e.code == '-') S.speed = y3_max(S.speed - .4f, 0);
        if (e.code >= '1' && e.code < '1' + SETS) choose((int)e.code - '1');
        if (e.x == 'h') S.help = !S.help;
    }
}
static void start(void) {
    build();
    S.yaw = .5f; S.pitch = .28f; S.speed = 1.2f; S.help = 1;
    choose(2);
}

#ifndef YV_HOST
__attribute__((section(".text.start"))) void _start(void) {
    y3a_open("Шестерни 3D", "Собираю передачу...");
    start();
    for (;;) {
        events();
        int w, h;
        step(y3a_frame(&w, &h));
        scene(w, h);
        y3_end();
        hud();
        yv_flush();
        yv_wait();
    }
}
#endif
