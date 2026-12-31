// ЫвакОС - "Цех": прогулка по заводскому цеху на движке Ыграни (yv3d.h). Большой механизм
// стоит: из него вынули пять шестерён. Найди их, верни на валы, и цех оживёт.
#include "yv3dapp.h"

enum { NEED = 5, MAX_BOX = 96, MAX_BALL = 24, MAX_FLAKE = 900, MAX_PUFF = 80 };
#define HALL_X 9.f              // цех: x от -9 до 9, z от -13 до 13
#define HALL_Z 13.f
#define HALL_H 7.f
#define EYE 1.68f

typedef struct { const y3mesh* mesh; y3mat mat; } Part;     // неподвижная часть цеха: одна сетка на материал
typedef struct { y3v p, v; float life; int stuck; } Ball;
typedef struct { y3v p, v; float life, size; u32 color; int add; } Puff;
typedef struct { y3v at; float r; int teeth; float turn, phase; int lost; } Gear;   // вал механизма

static struct {
    Part part[24]; int nparts;
    y3box box[MAX_BOX]; int nbox;
    const y3mesh *gear[8], *ball, *lamp, *bulb, *rod, *crankpin;
    y3mat steel, brass, red, snow, bulbOn, bulbOff, black;
    Gear g[8];
    y3v lostAt[NEED]; int taken[NEED]; int inHand, placed;
    y3cam cam; y3v pos; float vy, bob; int ground;
    Ball ball_[MAX_BALL]; int nextBall;
    Puff puff[MAX_PUFF]; int nextPuff;
    y3v flake[MAX_FLAKE];
    float time, power, angle, won, playTime;
    int torch, locked, help, slow;
    int fwd, back, left, right, run, jump;
    char note[96]; float noteT;
} G;

static float rnd(void) { return y3a_rnd(); }
static void note(const char* s) { yv_strlcpy(G.note, s, sizeof G.note); G.noteT = 4; }

// ---- постройка ----
static y3build B; static float g_uv;
static void solid(float x0, float y0, float z0, float x1, float y1, float z1) {
    if (G.nbox < MAX_BOX) G.box[G.nbox++] = y3_box(x0, y0, z0, x1, y1, z1);
}
static void at(float x, float y, float z) { B.m = y3_move(x, y, z); }
static void block(float x0, float y0, float z0, float x1, float y1, float z1, int hard) {
    at((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2);
    y3_add_box(&B, x1 - x0, y1 - y0, z1 - z0, g_uv);
    if (hard) solid(x0, y0, z0, x1, y1, z1);
}
static void part(u32 color, const y3tex* tex, float uv, float gloss) {
    Part* p = &G.part[G.nparts++];
    p->mesh = y3_done(&B);
    p->mat.color = color; p->mat.tex = tex; p->mat.uv = uv; p->mat.gloss = gloss; p->mat.emit = 0; p->mat.flags = 0;
}
static y3mat mat(u32 color, const y3tex* tex, float uv, float gloss, float emit) {
    y3mat m; m.color = color; m.tex = tex; m.uv = uv; m.gloss = gloss; m.emit = emit; m.flags = 0; return m;
}
// Земля снаружи: ровно у цеха, дальше сугробы и холмы.
static float ground(float x, float z) {
    float dx = y3_max(y3_abs(x) - HALL_X - 1, 0), dz = y3_max(y3_abs(z) - HALL_Z - 5, 0), d = y3_min(y3_sqrt(dx * dx + dz * dz) / 14, 1);
    return -.06f + d * (y3_noise(x * .12f, z * .12f, 64, 7) * 2.6f + y3_noise(x * .5f, z * .5f, 64, 8) * .35f);
}
// Стена вдоль z с проёмами окон: столбы между ними, низ и верх.
static void window_wall(float x0, float x1) {
    const float sill = 1.5f, top = 5.2f, half = 1.35f, step = 5.2f;
    block(x0, 0, -HALL_Z, x1, sill, HALL_Z, 1);
    block(x0, top, -HALL_Z, x1, HALL_H, HALL_Z, 1);
    float from = -HALL_Z;
    for (int i = 0; i < 5; ++i) {
        float c = (float)(i - 2) * step;
        block(x0, sill, from, x1, top, c - half, 1);
        from = c + half;
    }
    block(x0, sill, from, x1, top, HALL_Z, 1);
}
static void build(void) {
    const y3tex* brick = y3_texture(Y3_BRICK, 9, 0xA8553A, 0xB9AFA0, 11);
    const y3tex* conc = y3_texture(Y3_CONCRETE, 9, 0x9A9890, 0x77756E, 12);
    const y3tex* wood = y3_texture(Y3_WOOD, 8, 0xB98A54, 0x7C552E, 13);
    const y3tex* plate = y3_texture(Y3_PLATES, 9, 0x6F7F8C, 0x7A5A44, 14);
    const y3tex* iron = y3_texture(Y3_METAL, 8, 0xD8D4CC, 0xB49A80, 15);
    const y3tex* snow = y3_texture(Y3_SNOW, 8, 0xFFFFFF, 0xDCE6F2, 16);
    const float w = .35f;
    g_uv = .5f;
    // Кирпичные стены: две с окнами, задняя глухая, передняя с воротами во двор.
    B = y3_new(2000, 1000);
    window_wall(HALL_X, HALL_X + w); window_wall(-HALL_X - w, -HALL_X);
    block(-HALL_X - w, 0, HALL_Z, HALL_X + w, HALL_H, HALL_Z + w, 1);
    block(-HALL_X - w, 0, -HALL_Z - w, -1.8f, HALL_H, -HALL_Z, 1);
    block(1.8f, 0, -HALL_Z - w, HALL_X + w, HALL_H, -HALL_Z, 1);
    block(-1.8f, 3.6f, -HALL_Z - w, 1.8f, HALL_H, -HALL_Z, 1);
    part(0xFFFFFF, brick, 1, .05f);
    // Пол кусками: у каждого свои ближние лампы.
    for (int k = 0; k < 4; ++k) {
        B = y3_new(24, 12); g_uv = .25f;
        float z = -HALL_Z + (float)k * 6.5f;
        block(-HALL_X, -.4f, z, HALL_X, 0, z + 6.5f, 0);
        part(0xE8E4DC, conc, 1, .25f);
    }
    // Крыша и фермы.
    B = y3_new(24, 12); g_uv = .3f;
    block(-HALL_X - .8f, HALL_H, -HALL_Z - .8f, HALL_X + .8f, HALL_H + .25f, HALL_Z + .8f, 0);
    part(0xB8B4AC, wood, 1, 0);
    B = y3_new(4000, 2000); g_uv = 1;
    for (int i = -2; i <= 2; ++i) {
        float z = (float)i * 5.2f + 2.6f;
        if (z > HALL_Z) continue;
        block(-HALL_X, 6.3f, z - .1f, HALL_X, 6.5f, z + .1f, 0);
        block(-HALL_X, 6.85f, z - .1f, HALL_X, 7, z + .1f, 0);
        for (int k = 0; k < 12; ++k) {
            float x = -HALL_X + 1.5f * (float)k + .75f;
            B.m = y3_mm(y3_move(x, 6.68f, z), y3_rotz(k & 1 ? .75f : -.75f));
            y3_add_box(&B, .07f, .78f, .07f, 1);
        }
        for (int s = -1; s <= 1; s += 2) block((float)s * (HALL_X - .22f) - .13f, 0, z - .13f, (float)s * (HALL_X - .22f) + .13f, 6.4f, z + .13f, 1);
    }
    // Переплёты окон.
    for (int s = -1; s <= 1; s += 2)
        for (int i = -2; i <= 2; ++i) {
            float x = (float)s * (HALL_X + .17f), c = (float)i * 5.2f;
            for (int k = -1; k <= 1; ++k) { at(x, 3.35f, c + (float)k * .68f); y3_add_box(&B, .06f, 3.7f, .06f, 1); }
            for (int k = 0; k < 3; ++k) { at(x, 2.4f + (float)k * .95f, c); y3_add_box(&B, .06f, .06f, 2.7f, 1); }
        }
    part(0x3E5A50, iron, 1, .4f);
    // Трубы вдоль стены и бочки.
    B = y3_new(3000, 3000);
    for (int i = 0; i < 3; ++i) {
        B.m = y3_mm(y3_move(-8.6f, 5.55f + (float)i * .3f, -HALL_Z), y3_rotx(Y3_PI / 2));
        y3_add_cyl(&B, .1f, .1f, 2 * HALL_Z, 12, 0);
        for (int k = 0; k < 6; ++k) { B.m = y3_mm(y3_move(-8.6f, 5.55f + (float)i * .3f, -12 + (float)k * 4.7f), y3_rotx(Y3_PI / 2)); y3_add_cyl(&B, .15f, .15f, .12f, 12, 1); }
    }
    part(0xC8894A, iron, 1, .7f);
    B = y3_new(4000, 4000);
    static const float bar[6][3] = { { 7.9f, -10.6f, 0 }, { 7.1f, -11.6f, 0 }, { 8.1f, -11.7f, 0 }, { -8, 4.4f, 0 }, { -7.3f, 5.2f, 0 }, { 7.9f, -10.7f, .92f } };
    for (int i = 0; i < 6; ++i) {
        at(bar[i][0], bar[i][2], bar[i][1]); y3_add_cyl(&B, .32f, .32f, .9f, 20, 1);
        for (int k = 0; k < 3; ++k) { at(bar[i][0], bar[i][2] + .02f + (float)k * .42f, bar[i][1]); y3_add_cyl(&B, .345f, .345f, .05f, 20, 1); }
        solid(bar[i][0] - .3f, bar[i][2], bar[i][1] - .3f, bar[i][0] + .3f, bar[i][2] + .9f, bar[i][1] + .3f);
    }
    part(0xB03A2C, iron, 1, .5f);
    // Ящики, верстак и помост у механизма.
    B = y3_new(1200, 600); g_uv = .9f;
    static const float cr[9][4] = { { -7.6f, 0, -10.8f, 1.2f }, { -6.2f, 0, -11.5f, 1 }, { -7.5f, 1.2f, -10.9f, .8f }, { 5.9f, 0, 3, 1.2f }, { 7.2f, 0, 3.2f, 1.2f }, { 6.5f, 1.2f, 3.1f, 1 },
                                    { -4.6f, 0, -4.2f, 1 }, { 3.6f, 0, -5.8f, .8f }, { 4.5f, 0, -5.6f, .8f } };
    for (int i = 0; i < 9; ++i) { float h = cr[i][3] / 2; block(cr[i][0] - h, cr[i][1], cr[i][2] - h, cr[i][0] + h, cr[i][1] + h * 2, cr[i][2] + h, 1); }
    block(-8.6f, .82f, -3.4f, -7.4f, .92f, .4f, 1);
    for (int i = 0; i < 4; ++i) { float x = i & 1 ? -7.5f : -8.5f, z = i & 2 ? .3f : -3.3f; block(x - .06f, 0, z - .06f, x + .06f, .82f, z + .06f, 0); }
    part(0xFFFFFF, wood, 1, .1f);
    B = y3_new(600, 400); g_uv = .5f;
    block(-7.6f, 0, 8.6f, 7.6f, .3f, HALL_Z, 1);
    block(-7.4f, .3f, 12.3f, 7.4f, 6.1f, HALL_Z, 1);                        // плита, на ней валы
    block(6.2f, .3f, 9.2f, 7.2f, 1.4f, 10.4f, 1);                          // пульт
    part(0xFFFFFF, plate, 1, .35f);
    // Двор: снег, ёлки, крыльцо.
    B = y3_new(97 * 97, 96 * 96 * 2); at(0, 0, 0);
    y3_add_ground(&B, 96, 1.6f, .35f, ground);
    part(0xF4F8FF, snow, 1, .1f);
    Part* land = &G.part[G.nparts - 1]; land->mat.flags = Y3_NOSHADOW;
    static float tree[46][3];
    for (int i = 0; i < 46; ++i) {
        float a = (float)i * 2.399f, r = 24 + (float)(i % 9) * 4.5f;
        tree[i][0] = y3_sin(a) * r; tree[i][1] = y3_cos(a) * r; tree[i][2] = 1.5f + (float)(i * 7 % 10) * .12f;
    }
    for (int q = 0; q < 3; ++q) {           // хвоя, снег на лапах, стволы
        B = y3_new(46 * 90, 46 * 80);
        for (int i = 0; i < 46; ++i) {
            float x = tree[i][0], z = tree[i][1], s = tree[i][2], y = ground(x, z) - .1f;
            y3m base = y3_mm(y3_move(x, y, z), y3_scale(s, s, s));
            if (q == 2) { B.m = base; y3_add_cyl(&B, .16f, .1f, 1, 7, 0); continue; }
            for (int k = 0; k < 3; ++k) {
                float r = 1.25f - (float)k * .33f, h = 1.7f - (float)k * .2f;
                B.m = y3_mm(base, y3_move(0, .7f + (float)k * .95f + (q ? h * .42f : 0), 0));
                if (q) y3_add_cyl(&B, r * .62f, 0, h * .62f, 9, 0); else y3_add_cyl(&B, r, 0, h, 9, 0);
            }
        }
        part(q == 0 ? 0x274636 : q == 1 ? 0xF2F7FF : 0x5B4030, 0, 1, 0);
    }

    // Подвижное.
    G.steel = mat(0xB9C0C8, iron, 1, .9f, 0); G.brass = mat(0xE0A83C, iron, 1, .9f, 0); G.red = mat(0xC83A2A, iron, 1, .6f, 0);
    G.black = mat(0x33383E, iron, 1, .4f, 0);
    G.snow = mat(0xFFFFFF, 0, 1, .1f, .1f); G.bulbOn = mat(0xFFE2A8, 0, 1, 0, 5); G.bulbOff = mat(0x8A8578, 0, 1, .5f, 0);
    G.bulbOn.flags = G.bulbOff.flags = Y3_NOSHADOW;
    B = y3_new(300, 300); at(0, 0, 0); y3_add_sphere(&B, .07f, 12); G.ball = y3_done(&B);
    B = y3_new(400, 400); at(0, 0, 0); y3_add_cyl(&B, .42f, .1f, .28f, 24, 0); at(0, .28f, 0); y3_add_cyl(&B, .1f, .06f, .12f, 12, 1);
    at(0, .4f, 0); y3_add_cyl(&B, .015f, .015f, 1.7f, 6, 0); G.lamp = y3_done(&B);
    B = y3_new(300, 300); at(0, .1f, 0); y3_add_sphere(&B, .1f, 12); G.bulb = y3_done(&B);
    B = y3_new(24, 12); at(0, 0, 0); y3_add_box(&B, .16f, .1f, 1, 1); G.rod = y3_done(&B);
    B = y3_new(200, 200); at(0, 0, 0); y3_add_cyl(&B, .12f, .12f, .5f, 14, 1); G.crankpin = y3_done(&B);

    // Механизм: восемь шестерён в сцепке, у каждой угол от предыдущей. Пять из них вынуты.
    static const float mod = .055f;         // радиус на зуб, общий: иначе зубья не сойдутся
    static const int teeth[8] = { 32, 14, 24, 12, 20, 14, 28, 12 };
    static const float dir[8] = { 0, .35f, -.5f, .75f, .1f, -.75f, .5f, -.9f };
    float x = -5.6f, y = 2.9f;
    for (int i = 0; i < 8; ++i) {
        Gear* g = &G.g[i];
        g->teeth = teeth[i]; g->r = mod * (float)teeth[i];
        if (i) {
            float d = G.g[i - 1].r + g->r;
            x += y3_cos(dir[i]) * d; y += y3_sin(dir[i]) * d;
        }
        g->at = y3_v(x, y, 12.05f);
        g->lost = i & 1 || i == 4;
        // Поворот: соседи крутятся навстречу, зуб входит во впадину. Угол линии центров считаем от оси
        // z шестерни, она смотрит вверх после поворота лицом в зал.
        if (!i) { g->turn = 1; g->phase = 0; }
        else {
            Gear* p = &G.g[i - 1];
            g->turn = -p->turn * (float)p->teeth / (float)g->teeth;
            g->phase = y3_gear_phase(p->phase, p->teeth, g->teeth, dir[i]);
        }
        B = y3_new(teeth[i] * 64 + 400, teeth[i] * 32 + 300); at(0, 0, 0);
        y3_add_gear(&B, teeth[i], g->r, .22f, teeth[i] > 18 ? 5 : 3);
        G.gear[i] = y3_done(&B);
    }
    static const float lost[NEED][3] = { { -8, .92f, -1.2f }, { 6.5f, 2.2f, 3.1f }, { -6.3f, 1, -11.4f }, { 4, .8f, -5.7f }, { 2.6f, 0, -17.5f } };
    for (int i = 0; i < NEED; ++i) G.lostAt[i] = y3_v(lost[i][0], lost[i][1], lost[i][2]);
    solid(-60, -1, -60, -HALL_X - w, 0, 60);        // двор держит под ногами
    for (int i = 0; i < MAX_FLAKE; ++i) G.flake[i] = y3_v(rnd() * 44 - 22, rnd() * 14, rnd() * 44 - 22);
}
static void restart(void) {
    for (int i = 0; i < NEED; ++i) G.taken[i] = 0;
    G.inHand = G.placed = 0; G.power = 0; G.won = 0; G.playTime = 0; G.vy = 0;
    G.pos = y3_v(0, 0, -10); G.cam.yaw = 0; G.cam.pitch = .05f; G.cam.fov = 1.15f;
    G.help = 1;
    for (int i = 0; i < MAX_BALL; ++i) G.ball_[i].life = 0;
    for (int i = 0; i < MAX_PUFF; ++i) G.puff[i].life = 0;
}
// Номер вынутой шестерни по порядку: k-я поставленная занимает k-й пустой вал.
static int lost_index(int i) { int k = 0; for (int j = 0; j < i; ++j) k += G.g[j].lost; return k; }
static int present(int i) { return !G.g[i].lost || lost_index(i) < G.placed; }

static void puff(y3v p, y3v v, float life, float size, u32 color, int add) {
    Puff* q = &G.puff[G.nextPuff]; G.nextPuff = (G.nextPuff + 1) % MAX_PUFF;
    q->p = p; q->v = v; q->life = life; q->size = size; q->color = color; q->add = add;
}

// ---- шаг игры ----
static void step(float dt) {
    G.time += dt;
    if (!G.won) G.playTime += dt;
    if (G.noteT > 0) G.noteT -= dt;
    float sp = (G.run ? 5.6f : 3.1f) * dt, s = y3_sin(G.cam.yaw), c = y3_cos(G.cam.yaw);
    float f = (float)(G.fwd - G.back), r = (float)(G.right - G.left);
    if (f != 0 && r != 0) { f *= .7071f; r *= .7071f; }
    G.vy -= 14 * dt;
    if (G.jump && G.ground) { G.vy = 5; G.ground = 0; }
    G.jump = 0;
    y3v mv = y3_v((s * f + c * r) * sp, G.vy * dt, (c * f - s * r) * sp);
    G.ground = y3_walk(G.box, G.nbox, &G.pos, mv, .28f, 1.75f, .42f);
    if (G.ground && G.vy < 0) G.vy = 0;
    // За двор не уходим.
    G.pos.x = y3_clamp(G.pos.x, -20, 20); G.pos.z = y3_clamp(G.pos.z, -24, 20);
    int moving = (f != 0 || r != 0) && G.ground;
    G.bob += moving ? sp * 1.9f : 0;
    float lift = y3_max(ground(G.pos.x, G.pos.z), 0);
    G.cam.pos = y3_v(G.pos.x, G.pos.y + lift + EYE + (moving ? y3_sin(G.bob * 2) * .025f : 0), G.pos.z);

    for (int i = 0; i < NEED; ++i) {
        y3v d = y3_sub(G.lostAt[i], G.pos); d.y *= .4f;
        if (G.taken[i] || y3_len(d) > 1.5f) continue;
        G.taken[i] = 1; ++G.inHand;
        char t[96]; yv_snprintf(t, sizeof t, "Шестерня %d из %d. Неси к механизму у дальней стены", G.placed + G.inHand, NEED); note(t);
        for (int k = 0; k < 10; ++k) puff(G.lostAt[i], y3_v(rnd() - .5f, rnd() * 1.5f, rnd() - .5f), .7f, .06f, 0xFFC860, 1);
    }
    if (G.inHand && G.pos.z > 8.2f && y3_abs(G.pos.x) < 7.2f) {
        for (int i = 0; i < 8; ++i)
            if (G.g[i].lost && lost_index(i) >= G.placed && lost_index(i) < G.placed + G.inHand)
                for (int k = 0; k < 6; ++k) puff(y3_add(G.g[i].at, y3_v((rnd() - .5f) * G.g[i].r, (rnd() - .5f) * G.g[i].r, -.3f)), y3_v(rnd() - .5f, rnd(), -1), .6f, .05f, 0xFFB040, 1);
        G.placed += G.inHand; G.inHand = 0;
        if (G.placed == NEED) { G.won = G.time; note("Механизм на ходу. Цех работает!"); }
        else { char t[96]; yv_snprintf(t, sizeof t, "Поставлено %d из %d", G.placed, NEED); note(t); }
    }
    G.power += ((G.placed == NEED ? 1.f : 0) - G.power) * y3_min(dt * .7f, 1);
    G.angle += G.power * dt * .55f;
    if (G.angle > 2 * Y3_PI * 1680) G.angle = 0;
    if (G.power > .5f && rnd() < dt * 7) puff(y3_v(-5.6f + (rnd() - .5f) * .3f, .5f, 11.6f), y3_v((rnd() - .5f) * .4f, .5f, -.4f - rnd() * .3f), 2.4f, .2f, 0xD8D4CC, 0);

    for (int i = 0; i < MAX_BALL; ++i) {
        Ball* b = &G.ball_[i];
        if (b->life <= 0) continue;
        b->life -= dt;
        if (b->stuck) continue;
        b->v.y -= 9.8f * dt;
        float len = y3_len(b->v), far = len * dt; y3v n, d = y3_mul(b->v, 1 / y3_max(len, 1e-4f));
        float t = y3_ray(G.box, G.nbox, b->p, d, far + .07f, &n, 0);
        y3v next = y3_add(b->p, y3_mul(b->v, dt));
        float gy = y3_max(ground(next.x, next.z), 0) + .05f;
        if (t >= 0 || next.y < gy) {
            y3v hit = t >= 0 ? y3_add(b->p, y3_mul(d, y3_max(t - .05f, 0))) : y3_v(next.x, gy, next.z);
            if (t < 0) n = y3_v(0, 1, 0);
            for (int k = 0; k < 7; ++k) puff(hit, y3_add(y3_mul(n, 1 + rnd()), y3_v((rnd() - .5f) * 2, rnd() * 1.5f, (rnd() - .5f) * 2)), .6f, .05f, 0xFFFFFF, 0);
            b->p = hit; b->stuck = 1; b->life = 12;
        } else b->p = next;
    }
    for (int i = 0; i < MAX_PUFF; ++i) {
        Puff* p = &G.puff[i];
        if (p->life <= 0) continue;
        p->life -= dt; p->p = y3_add(p->p, y3_mul(p->v, dt));
        if (p->size < .1f) p->v.y -= 5 * dt;
    }
    for (int i = 0; i < MAX_FLAKE; ++i) {
        y3v* p = &G.flake[i];
        p->y -= (.7f + (float)(i & 7) * .07f) * dt; p->x += y3_sin(G.time * .6f + (float)i) * .25f * dt - .2f * dt;
        if (p->y < 0) p->y += 14;
        // Снег едет вместе с человеком: коробка 44 м вокруг него.
        if (p->x < G.pos.x - 22) p->x += 44;
        if (p->x > G.pos.x + 22) p->x -= 44;
        if (p->z < G.pos.z - 22) p->z += 44;
        if (p->z > G.pos.z + 22) p->z -= 44;
    }
}
static void throw_ball(void) {
    Ball* b = &G.ball_[G.nextBall]; G.nextBall = (G.nextBall + 1) % MAX_BALL;
    y3v f = y3_cam_forward(&G.cam);
    b->p = y3_add(G.cam.pos, y3_add(y3_mul(f, .4f), y3_v(0, -.12f, 0)));
    b->v = y3_add(y3_mul(f, 13), y3_v(0, 1.6f, 0)); b->life = 6; b->stuck = 0;
}

// ---- картинка ----
static y3m facing(y3v at, float a) { return y3_mm(y3_move(at.x, at.y, at.z), y3_mm(y3_rotx(-Y3_PI / 2), y3_roty(a))); }
static void scene(int w, int h) {
    y3_begin(w, h, &G.cam);
    y3_sky(0x3D6FB0, 0xE6D9CC, 95);
    y3_ambient(0x5C5048, 0x8FA6C8, .62f);
    y3_sun(y3_v(-.78f, -.46f, .30f), 0xFFDCA8, 3.1f, y3_v(0, 2, G.pos.z < -14 ? -12 : 0), 19);
    for (int i = 0; i < G.nparts; ++i) y3_draw(G.part[i].mesh, y3_move(0, 0, 0), &G.part[i].mat);

    static const float lamps[6][2] = { { -4, -7.8f }, { 4, -7.8f }, { -4, 0 }, { 4, 0 }, { -4, 7.8f }, { 4, 7.8f } };
    float on = .55f + .45f * G.power;
    for (int i = 0; i < 6; ++i) {
        y3v p = y3_v(lamps[i][0], 4.7f, lamps[i][1]);
        y3m m = y3_move(p.x, p.y, p.z);
        y3_draw(G.lamp, m, &G.black);
        int lit = G.power > .2f || !(i & 1);
        y3_draw(G.bulb, m, lit ? &G.bulbOn : &G.bulbOff);
        if (!lit) continue;
        y3_spot(y3_add(p, y3_v(0, .1f, 0)), y3_v(0, -1, 0), 1.35f, 10, 0xFFC480, 5.5f * on);
        y3_glow(y3_add(p, y3_v(0, .05f, 0)), .75f, 0xFFB868, .42f * on, 1);
    }
    if (G.torch) y3_spot(y3_add(G.cam.pos, y3_v(0, -.15f, 0)), y3_cam_forward(&G.cam), .42f, 26, 0xF4F0E4, 9);

    for (int i = 0; i < 8; ++i) {
        const Gear* g = &G.g[i];
        // Штырь виден всегда: по пустым валам понятно, чего не хватает.
        y3_draw(G.crankpin, y3_mm(y3_move(g->at.x, g->at.y, g->at.z + .3f), y3_rotx(-Y3_PI / 2)), &G.black);
        if (present(i)) y3_draw(G.gear[i], facing(g->at, g->phase + G.angle * g->turn), i & 1 ? &G.brass : i == 4 ? &G.red : &G.steel);
    }
    {   // Шатун на первой шестерне толкает поршень.
        const Gear* g = &G.g[0];
        float a = G.angle * g->turn, cr = g->r * .55f;
        y3v pin = y3_v(g->at.x + y3_sin(a) * cr, g->at.y + y3_cos(a) * cr, g->at.z - .24f);
        float len = 1.9f, dx = g->at.x - pin.x, dy = y3_sqrt(len * len - dx * dx);
        y3v head = y3_v(g->at.x, pin.y - dy, pin.z);
        y3_draw(G.crankpin, y3_mm(y3_move(pin.x, pin.y, pin.z + .25f), y3_mm(y3_rotx(-Y3_PI / 2), y3_scale(.6f, .8f, .6f))), &G.black);
        y3v mid = y3_mul(y3_add(pin, head), .5f), d = y3_norm(y3_sub(pin, head));
        y3m m = { { d.y, 0, d.x, mid.x, -d.x, 0, d.y, mid.y, 0, -1, 0, mid.z } };
        y3_draw(G.rod, y3_mm(m, y3_scale(1, 1, len)), &G.red);
        y3_draw(G.crankpin, y3_mm(y3_move(head.x, head.y - .25f, head.z), y3_scale(1.7f, 1, 1.7f)), &G.steel);
    }
    for (int i = 0, k = 0; i < 8; ++i) {
        if (!G.g[i].lost) continue;
        if (!G.taken[k]) {
            y3v p = G.lostAt[k];
            p.y += .55f + G.g[i].r * .35f + y3_sin(G.time * 2 + (float)k) * .06f;
            y3_draw(G.gear[i], y3_mm(y3_move(p.x, p.y, p.z), y3_mm(y3_roty(G.time * .9f), y3_mm(y3_rotx(Y3_PI / 2), y3_scale(.55f, .55f, .55f)))), i & 1 ? &G.brass : &G.red);
            y3_glow(p, .8f, 0xFFB040, .22f + .08f * y3_sin(G.time * 3), 1);
            y3_lamp(y3_add(p, y3_v(0, .5f, 0)), 3.2f, 0xFFB050, 1.3f);
        }
        ++k;
    }
    for (int i = 0; i < MAX_BALL; ++i) if (G.ball_[i].life > 0) { y3v p = G.ball_[i].p; float s = G.ball_[i].stuck ? y3_min(G.ball_[i].life / 6, 1) : 1; y3_draw(G.ball, y3_mm(y3_move(p.x, p.y, p.z), y3_scale(s, s, s)), &G.snow); }
    for (int i = 0; i < MAX_FLAKE; ++i) {
        y3v p = G.flake[i];
        if (y3_abs(p.x) < HALL_X + 1 && y3_abs(p.z) < HALL_Z + 1) continue;     // под крышей не идёт
        y3_glow(p, .028f + (float)(i & 3) * .006f, 0xFFFFFF, .9f, 0);
    }
    for (int i = 0; i < MAX_PUFF; ++i) {
        const Puff* p = &G.puff[i];
        if (p->life > 0) y3_glow(p->p, p->size * (p->size > .1f ? 3.4f - p->life * .8f : 1), p->color, y3_min(p->life, 1) * (p->size > .1f ? .16f : 1), p->add);
    }
}
static void hud(void) {
    int w = y3g.w, h = y3g.h;
    float k = (float)h / 720;
    u32 big = YV_STYLE((int)y3_max(26 * k, 14), YV_W_BOLD), mid = YV_STYLE((int)y3_max(18 * k, 12), YV_W_MEDIUM);
    int m = (int)(22 * k), line = (int)(28 * k);
    char t[96];
    yv_rect(w / 2 - 1, h / 2 - 1, 3, 3, 0xFFF4DC);
    if (G.won) yv_snprintf(t, sizeof t, "Механизм запущен за %d:%02d", (int)G.playTime / 60, (int)G.playTime % 60);
    else yv_snprintf(t, sizeof t, "Шестерни: %d из %d", G.placed + G.inHand, NEED);
    yv_text_ex(m + 1, m + 1, t, 0x101418, big); yv_text_ex(m, m, t, 0xFFE9BE, big);
    if (G.noteT > 0) {
        int tw = yv_text_width_ex(G.note, mid);
        yv_text_ex((w - tw) / 2 + 1, h - m - line + 1, G.note, 0x101418, mid); yv_text_ex((w - tw) / 2, h - m - line, G.note, 0xFFFFFF, mid);
    }
    if (G.slow) {
        yv_snprintf(t, sizeof t, "%d кадров/с, %dx%d, треугольников %d, потоков %d", y3a.fps, w, h, y3g.drawn, y3g.workers + 1);
        yv_text_ex(m, m + line + (int)(10 * k), t, 0xE8E8E8, mid);
    }
    if (G.help) {
        static const char row[6][128] = { "Собери пять шестерён и отнеси к механизму у дальней стены", "W A S D: идти, Shift или X: бегом, пробел: прыжок",
            "Мышь: смотреть, левая кнопка: бросить снежок", "F: фонарь, I: счётчик кадров, R: сначала", "Esc: отпустить мышь, H: эта подсказка", "Щёлкни, чтобы начать" };
        int bw = (int)(640 * k), bh = (int)(218 * k), x = (w - bw) / 2, y = (h - bh) / 2;
        yv_rect(x - 3, y - 3, bw + 6, bh + 6, 0xEBCA86); yv_rect(x, y, bw, bh, 0x14243A);
        for (int i = 0; i < 6; ++i) yv_text_ex(x + m, y + (int)(16 * k) + i * (int)(32 * k), row[i], i == 0 || i == 5 ? 0xEBCA86 : 0xF7EFDD, mid);
    }
}
static void lock(int on) { G.locked = on && yv_mouse_lock(1) == 0; if (!on) yv_mouse_lock(0); }
static void key(const yv_event* e, int down) {
    unsigned k = (unsigned)e->x;
    if (yv_up(k)) G.fwd = down;
    else if (yv_down(k)) G.back = down;
    else if (yv_left(k)) G.left = down;
    else if (yv_right(k)) G.right = down;
    else if (k == 'x') G.run = down;
    if (e->type == YV_EV_KEY) G.run = G.run || (e->code >= 'A' && e->code <= 'Z');      // Shift виден по заглавной букве
    if (!down) { if (!G.fwd && !G.back && !G.left && !G.right && k != 'x') G.run = 0; return; }
    if (e->code == ' ') G.jump = 1;
    if (k == 'f') G.torch = !G.torch;
    if (k == 'i') G.slow = !G.slow;
    if (k == 'h') G.help = !G.help;
    if (k == 'r') restart();
}
static void events(void) {
    static int mx, my, drag;
    yv_event e;
    while (yv_poll(&e)) {
        float s = 0; int dx = 0, dy = 0;
        switch (e.type) {
        case YV_EV_CLOSE: yv_exit(); break;
        case YV_EV_KEY: key(&e, 1); break;
        case YV_EV_KEYUP: key(&e, 0); break;
        case YV_EV_CLICK:
            if (e.code != 0) break;
            if (!G.locked) { lock(1); G.help = 0; mx = e.x; my = e.y; }
            else throw_ball();
            break;
        case YV_EV_MOVE: s = .0022f; dx = e.x; dy = e.y; break;
        case YV_EV_MOUSE:       // захватить мышь не дали: крутим, пока держат правую кнопку
            if (drag && (e.code & 2)) { s = .005f; dx = e.x - mx; dy = e.y - my; }
            drag = (e.code & 2) != 0; mx = e.x; my = e.y;
            break;
        case YV_EV_UNLOCK: G.locked = 0; G.fwd = G.back = G.left = G.right = G.run = 0; note("Мышь свободна. Щёлкни по окну, чтобы продолжить"); break;
        }
        if (s > 0) {
            G.cam.yaw += (float)dx * s;
            if (G.cam.yaw > Y3_PI) G.cam.yaw -= 2 * Y3_PI;
            if (G.cam.yaw < -Y3_PI) G.cam.yaw += 2 * Y3_PI;
            G.cam.pitch = y3_clamp(G.cam.pitch - (float)dy * s, -1.45f, 1.45f);
        }
    }
}
#ifndef CEH_NO_MAIN
__attribute__((section(".text.start"))) void _start(void) {
    y3a_open("Цех", "Собираю цех...");
    build();
    restart();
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
