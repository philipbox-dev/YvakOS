// ЫвакОС - "Лабиринт НИИ": коридоры института на движке Ыграни (yv3d.h). Половина ламп
// перегорела, где выход - никто не помнит. Лабиринт каждый раз новый, лучшее время запоминается.
#include "yv3dapp.h"

enum { MAP = 21, AREA = 7, AREAS = (MAP / AREA) * (MAP / AREA), MAX_LAMPS = 100, NEAR_LAMPS = 14, PARTS = 9 };
#define CELL 2.4f               // метров на клетку
#define TALL 2.8f               // высота потолка
#define EYE 1.62f
#define RECORD "labirint.rec"   // миллисекунды
enum { P_WALL, P_FLOOR, P_CEIL, P_WOOD, P_METAL, P_TUBE, P_RED, P_PAPER, P_FRAME };
enum { WAY, WALL, EXIT };

typedef struct { y3v at; int broken; float phase; } Lamp;
static struct {
    u8 map[MAP][MAP];
    y3build part[PARTS];                    // черновики: на них строится каждый новый лабиринт
    const y3mesh* area[AREAS][PARTS]; y3mat mat[PARTS];
    y3mesh pool[AREAS][PARTS];
    Lamp lamp[MAX_LAMPS]; int nlamps;
    const y3mesh *tube, *door, *sign; y3mat lit, dead, doorMat, signMat;
    y3cam cam; y3v pos; float vy, bob, time, played;
    int ground, running, won, locked, torch, showMap, stats, fresh, drag, mx, my;
    u32 best;
} L;

static int cell(int x, int y) { return x < 0 || y < 0 || x >= MAP || y >= MAP ? WALL : L.map[y][x]; }
static u32 dice(int x, int y, u32 s) { return y3_hash((u32)x, (u32)y, s + (u32)L.fresh * 977) >> 4; }

// Обход в глубину со своим стеком: до каждой клетки ведёт ровно одна дорога.
static void carve(void) {
    static int stack[MAP * MAP];
    static const int dx[4] = { 2, -2, 0, 0 }, dy[4] = { 0, 0, 2, -2 };
    yv_memset(L.map, WALL, sizeof L.map);
    int n = 0;
    stack[n++] = MAP + 1; L.map[1][1] = WAY;
    while (n) {
        int x = stack[n - 1] % MAP, y = stack[n - 1] / MAP, first = yv_rand() & 3, moved = 0, odd = yv_rand() & 1 ? 1 : 3;
        for (int k = 0; k < 4 && !moved; ++k) {
            int d = (first + k * odd) & 3, nx = x + dx[d], ny = y + dy[d];
            if (nx <= 0 || ny <= 0 || nx >= MAP - 1 || ny >= MAP - 1 || L.map[ny][nx] == WAY) continue;
            L.map[y + dy[d] / 2][x + dx[d] / 2] = WAY; L.map[ny][nx] = WAY;
            stack[n++] = ny * MAP + nx;
            moved = 1;
        }
        if (!moved) --n;
    }
    // Пара лишних проходов: в чистом дереве любая ошибка - тупик, а так можно и кругом выйти.
    for (int i = 0; i < 9; ++i) {
        int x = 2 + yv_rand() % (MAP - 4), y = 2 + yv_rand() % (MAP - 4);
        if (L.map[y][x] == WALL && ((L.map[y][x - 1] == WAY && L.map[y][x + 1] == WAY && (x & 1) == 0 && (y & 1)) ||
                                    (L.map[y - 1][x] == WAY && L.map[y + 1][x] == WAY && (y & 1) == 0 && (x & 1)))) L.map[y][x] = WAY;
    }
    L.map[MAP - 2][MAP - 1] = EXIT;
}

// ---- рисунки ----
// Стена НИИ целиком, от потолка до плинтуса: побелка, красная отбивка, масляная краска.
static const y3tex* wall_paint(void) {
    const int bits = 9, n = 1 << bits;
    y3tex* t = y3_tex_new(bits);
    for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
        float fx = (float)x / (float)n, fy = (float)y / (float)n, big = y3_fbm(fx * 5, fy * 5, 5, 31), fine = y3_fbm(fx * 40, fy * 40, 40, 32);
        u32 c;
        if (fy > .955f) c = 0x4A3426;
        else if (fy > .50f) { c = y3_tint(0x5F8268, .86f + big * .28f); if (fine > .74f && big > .56f) c = 0xB8B4A2; }     // краска облупилась
        else if (fy > .485f) c = 0x9A3326;
        else { c = y3_tint(0xE6E1D2, .84f + big * .26f); if (fy < .12f && big > .58f) c = y3_blend(c, 0xA08C62, .5f); }     // потёк с потолка
        t->lv[0][y * n + x] = y3_tint(c, .94f + fine * .12f);
    }
    y3_tex_done(t);
    return t;
}
// Линолеум в шашку, местами протёртый.
static const y3tex* floor_paint(void) {
    const int bits = 9, n = 1 << bits;
    y3tex* t = y3_tex_new(bits);
    for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
        float fx = (float)x / (float)n, fy = (float)y / (float)n, big = y3_fbm(fx * 4, fy * 4, 4, 41), fine = y3_fbm(fx * 48, fy * 48, 48, 42);
        int tx = x * 4 % n, ty = y * 4 % n, seam = tx < 6 || ty < 6;
        u32 c = (x * 4 / n + y * 4 / n) & 1 ? 0x8A6A4C : 0xB39A78;
        c = seam ? 0x4C3A2A : y3_tint(c, .74f + big * .46f + fine * .1f);
        t->lv[0][y * n + x] = c;
    }
    y3_tex_done(t);
    return t;
}

// ---- постройка ----
static y3m side_at(int x, int y, int side) {        // стена клетки: начало у плинтуса посередине, z смотрит в коридор
    static const float turn[4] = { Y3_PI / 2, -Y3_PI / 2, 0, Y3_PI };
    static const float ox[4] = { -.5f, .5f, 0, 0 }, oz[4] = { 0, 0, -.5f, .5f };
    return y3_mm(y3_move(((float)x + ox[side]) * CELL, 0, ((float)y + oz[side]) * CELL), y3_roty(turn[side]));
}
static void block(int part, y3m base, float x, float y, float z, float w, float h, float d) {
    L.part[part].m = y3_mm(base, y3_move(x, y, z));
    y3_add_box(&L.part[part], w, h, d, 1);
}
static void wall(int x, int y, int side) {
    y3m m = side_at(x, y, side);
    const float a = CELL / 2;
    L.part[P_WALL].m = m;
    y3_quad(&L.part[P_WALL], y3_v(a, TALL, 0), y3_v(-a, TALL, 0), y3_v(-a, 0, 0), y3_v(a, 0, 0), 1, 1);
    u32 k = dice(x * 4 + side, y, 71) % 100;
    if (k < 20) {                                   // запертый кабинет
        block(P_WOOD, m, 0, 1.03f, .03f, .92f, 2.06f, .05f);
        for (int s = -1; s <= 1; s += 2) block(P_FRAME, m, (float)s * .51f, 1.08f, .04f, .1f, 2.16f, .09f);
        block(P_FRAME, m, 0, 2.12f, .04f, 1.12f, .1f, .09f);
        block(P_METAL, m, -.36f, 1.02f, .08f, .13f, .03f, .06f);
        block(P_PAPER, m, 0, 1.62f, .06f, .34f, .13f, .01f);
    } else if (k < 36) {                            // батарея
        for (int i = 0; i < 9; ++i) block(P_PAPER, m, -.44f + (float)i * .11f, .42f, .09f, .085f, .56f, .1f);
        block(P_METAL, m, 0, .2f, .09f, 1.2f, .04f, .04f); block(P_METAL, m, 0, .64f, .09f, 1.2f, .04f, .04f);
    } else if (k < 44) {                            // стенгазета
        block(P_FRAME, m, 0, 1.5f, .02f, 1.3f, .86f, .03f);
        for (int i = 0; i < 5; ++i) block(i == 2 ? P_RED : P_PAPER, m, -.45f + (float)(i % 3) * .43f, i < 3 ? 1.7f : 1.3f, .04f, .33f, i < 3 ? .26f : .34f, .01f);
    } else if (k < 50) {                            // пожарный щит: ведро конусом
        block(P_RED, m, 0, 1.35f, .02f, .8f, .9f, .03f);
        L.part[P_METAL].m = y3_mm(m, y3_mm(y3_move(-.16f, 1.6f, .16f), y3_rotx(Y3_PI)));
        y3_add_cyl(&L.part[P_METAL], .13f, .02f, .34f, 12, 0);
        block(P_METAL, m, .2f, 1.35f, .06f, .05f, .7f, .04f);
    }
    if (dice(x * 4 + side, y, 5) % 3 == 0) {        // трубы под потолком
        block(P_METAL, m, 0, TALL - .22f, .1f, CELL, .07f, .07f);
        block(P_TUBE, m, 0, TALL - .36f, .1f, CELL, .11f, .11f);
    }
}
static void build_cell(int x, int y) {
    float cx = (float)x * CELL, cz = (float)y * CELL, a = CELL / 2, u = .5f;
    float u0 = (float)(x & 1) * u, v0 = (float)(y & 1) * u;
    for (int top = 0; top < 2; ++top) {
        y3build* b = &L.part[top ? P_CEIL : P_FLOOR];
        float h = top ? TALL : 0; y3v n = y3_v(0, top ? -1 : 1, 0);
        b->m = y3_move(cx, 0, cz);
        u32 k = y3_vert(b, y3_v(-a, h, a), n, u0, v0);
        y3_vert(b, y3_v(a, h, a), n, u0 + u, v0); y3_vert(b, y3_v(a, h, -a), n, u0 + u, v0 + u); y3_vert(b, y3_v(-a, h, -a), n, u0, v0 + u);
        if (top) { y3_tri(b, k, k + 2, k + 1); y3_tri(b, k, k + 3, k + 2); } else { y3_tri(b, k, k + 1, k + 2); y3_tri(b, k, k + 2, k + 3); }
    }
    static const int dx[4] = { -1, 1, 0, 0 }, dy[4] = { 0, 0, -1, 1 };
    for (int s = 0; s < 4; ++s) if (cell(x + dx[s], y + dy[s]) == WALL) wall(x, y, s);
    int near_exit = x > MAP - 5 && y > MAP - 5;
    if ((x & 1) && (y & 1) && L.nlamps < MAX_LAMPS && (dice(x, y, 3) % 5 < 3 || (x == 1 && y == 1) || near_exit)) {
        Lamp* l = &L.lamp[L.nlamps++];
        l->at = y3_v(cx, TALL - .1f, cz); l->broken = !near_exit && x + y > 2 && dice(x, y, 4) % 4 == 0; l->phase = (float)(dice(x, y, 6) % 100);
    }
}
// Вершины сеток живут в кусках, взятых один раз: новый лабиринт пишется поверх старого.
static void copy_part(int a, int p) {
    y3mesh *from = L.part[p].mesh, *to = &L.pool[a][p];
    if (!from->ni) { L.area[a][p] = 0; return; }
    if (to->nv < from->nv) { to->v = (y3vert*)y3_alloc((u64)(from->nv + from->nv / 3) * sizeof(y3vert)); to->nv = from->nv + from->nv / 3; }
    if (to->ni < from->ni) { to->i = (u32*)y3_alloc((u64)(from->ni + from->ni / 3) * 4); to->ni = from->ni + from->ni / 3; }
    static y3mesh shown[AREAS][PARTS];
    y3mesh* m = &shown[a][p];
    *m = *from; m->v = to->v; m->i = to->i;
    yv_memcpy(m->v, from->v, (u64)from->nv * sizeof(y3vert)); yv_memcpy(m->i, from->i, (u64)from->ni * 4);
    y3build b = { m, 0, 0, { { 0 } } };
    L.area[a][p] = y3_done(&b);
}
static void new_maze(void) {
    ++L.fresh; L.nlamps = 0;
    carve();
    for (int a = 0; a < AREAS; ++a) {
        for (int p = 0; p < PARTS; ++p) L.part[p].mesh->nv = L.part[p].mesh->ni = 0;
        int ax = a % (MAP / AREA) * AREA, ay = a / (MAP / AREA) * AREA;
        for (int y = ay; y < ay + AREA; ++y) for (int x = ax; x < ax + AREA; ++x) if (L.map[y][x] == WAY) build_cell(x, y);
        for (int p = 0; p < PARTS; ++p) copy_part(a, p);
    }
    L.pos = y3_v(CELL, 0, CELL); L.vy = L.bob = L.played = 0; L.won = 0;
    L.cam.pitch = 0; L.cam.fov = 1.15f;
    L.cam.yaw = cell(2, 1) == WAY ? Y3_PI / 2 : 0;          // лицом в проход, а не в стену
}
// "ВЫХОД" точками 5x7: шрифта в трёхмерной сцене нет.
static void build_sign(void) {
    static const u8 dots[5][7] = { { 30, 17, 17, 30, 17, 17, 30 }, { 17, 17, 17, 29, 19, 19, 29 }, { 17, 17, 10, 4, 10, 17, 17 },
                                   { 14, 17, 17, 17, 17, 17, 14 }, { 6, 10, 10, 10, 10, 31, 17 } };
    y3build b = y3_new(200 * 24, 200 * 12);
    for (int c = 0; c < 5; ++c) for (int y = 0; y < 7; ++y) for (int x = 0; x < 5; ++x) {
        if (!(dots[c][y] >> (4 - x) & 1)) continue;
        b.m = y3_move(((float)(c * 6 + x) - 14) * .045f, (3 - (float)y) * .045f, 0);
        y3_add_box(&b, .04f, .04f, .03f, 1);
    }
    L.sign = y3_done(&b);
}
static y3mat mat(u32 color, const y3tex* tex, float gloss, float emit) { y3mat m = { color, tex, 1, gloss, emit, 0 }; return m; }
static void build(void) {
    const y3tex* iron = y3_texture(Y3_METAL, 8, 0xD8D4CC, 0xB49A80, 15);
    const y3tex* wood = y3_texture(Y3_WOOD, 8, 0xB98A54, 0x7C552E, 13);
    L.mat[P_WALL] = mat(0xFFFFFF, wall_paint(), .3f, 0); L.mat[P_FLOOR] = mat(0xFFFFFF, floor_paint(), .55f, 0);
    L.mat[P_CEIL] = mat(0xD8D4C8, y3_texture(Y3_CONCRETE, 8, 0xE8E4DA, 0xCFC9BC, 12), .05f, 0);
    L.mat[P_WOOD] = mat(0xC99A6C, wood, .4f, 0); L.mat[P_METAL] = mat(0x9AA4AC, iron, .8f, 0); L.mat[P_TUBE] = mat(0x6E8A78, iron, .4f, 0);
    L.mat[P_RED] = mat(0xB0302A, 0, .4f, 0); L.mat[P_PAPER] = mat(0xEEE8D8, 0, .25f, 0); L.mat[P_FRAME] = mat(0x6A4630, wood, .3f, 0);
    L.lit = mat(0xFFF6DC, 0, 0, 5); L.dead = mat(0x8E8C84, 0, .5f, 0);
    L.doorMat = mat(0x8E2A24, iron, .5f, .05f); L.signMat = mat(0xFFE9C8, 0, 0, 4);
    for (int p = 0; p < PARTS; ++p) L.part[p] = y3_new(12000, 8000);
    y3build b = y3_new(100, 60);
    b.m = y3_move(0, .03f, 0); y3_add_box(&b, 1.2f, .05f, .16f, 1);
    L.tube = y3_done(&b);
    b = y3_new(200, 100);
    b.m = y3_move(0, TALL / 2, -.05f); y3_add_box(&b, CELL, TALL, .1f, 1);
    for (int s = -1; s <= 1; s += 2) { b.m = y3_move((float)s * .57f, 1.1f, .03f); y3_add_box(&b, 1.1f, 2.2f, .06f, 1); b.m = y3_move((float)s * .1f, 1.05f, .1f); y3_add_box(&b, .04f, .4f, .06f, 1); }
    L.door = y3_done(&b);
    build_sign();
}

// ---- шаг ----
static void step(float dt) {
    L.time += dt;
    if (L.won || !L.running) return;
    L.played += dt;
    int go = y3k.key['w'] || y3k.arrow[2], back = y3k.key['s'] || y3k.arrow[3];
    float r = (float)(y3k.key['d'] - y3k.key['a']), f = (float)(go - back);
    L.cam.yaw += (float)(y3k.arrow[1] - y3k.arrow[0]) * 2.3f * dt;
    if (L.cam.yaw > Y3_PI) L.cam.yaw -= 2 * Y3_PI;
    if (L.cam.yaw < -Y3_PI) L.cam.yaw += 2 * Y3_PI;
    if (f != 0 && r != 0) { f *= .7071f; r *= .7071f; }
    float sp = (y3k.key['x'] ? 5.4f : 3.6f) * dt, s = y3_sin(L.cam.yaw), c = y3_cos(L.cam.yaw);
    y3box near_[9]; int n = 0;
    int px = (int)(L.pos.x / CELL + .5f), py = (int)(L.pos.z / CELL + .5f);
    for (int y = py - 1; y <= py + 1; ++y) for (int x = px - 1; x <= px + 1; ++x)
        if (cell(x, y) == WALL) near_[n++] = y3_box(((float)x - .5f) * CELL, -1, ((float)y - .5f) * CELL, ((float)x + .5f) * CELL, 4, ((float)y + .5f) * CELL);
    y3_walk(near_, n, &L.pos, y3_v((s * f + c * r) * sp, 0, (c * f - s * r) * sp), .3f, 1.75f, 0);
    if (f != 0 || r != 0) L.bob += sp * 1.9f;
    L.cam.pos = y3_v(L.pos.x, EYE + y3_sin(L.bob * 2) * .025f, L.pos.z);
    if (L.pos.x > ((float)MAP - 1.5f) * CELL - .55f && py == MAP - 2) {
        L.won = 1;
        y3a_release();
        u32 t = (u32)(L.played * 1000);
        if (!L.best || t < L.best) { L.best = t; y3a_save(RECORD, t); }
    }
}
static float glow_of(const Lamp* l) {
    if (!l->broken) return 1;
    float t = L.time * 9 + l->phase;                // неисправная: то гаснет, то дёргается
    u32 h = y3_hash((u32)y3_floor(t), (u32)l->phase, 8) & 7;
    return h < 4 ? .06f : h < 6 ? .5f : 1;
}
static void scene(int w, int h) {
    L.cam.pos.y = y3_max(L.cam.pos.y, 1);
    y3_begin(w, h, &L.cam);
    y3_sky(0x0A0C10, 0x15181C, 26);
    y3_ambient(0x8A8272, 0xA8A294, .34f);
    y3g.sunOn = 0;
    for (int a = 0; a < AREAS; ++a) for (int p = 0; p < PARTS; ++p) if (L.area[a][p]) y3_draw(L.area[a][p], y3_move(0, 0, 0), &L.mat[p]);
    // Светят только ближние: дальние всё равно в дымке, а ламп движок берёт не больше 32.
    static int used[MAX_LAMPS];
    yv_memset(used, 0, sizeof used);
    for (int k = 0; k < NEAR_LAMPS; ++k) {
        int best = -1; float bd = 26 * 26;
        for (int i = 0; i < L.nlamps; ++i) {
            y3v d = y3_sub(L.lamp[i].at, L.cam.pos); float q = y3_dot(d, d);
            if (!used[i] && q < bd) { bd = q; best = i; }
        }
        if (best < 0) break;
        used[best] = 1;
        const Lamp* l = &L.lamp[best];
        float g = glow_of(l);
        y3_lamp(y3_add(l->at, y3_v(0, -.35f, 0)), 6.4f, 0xFFE4B8, 1.35f * g);
        y3_glow(y3_add(l->at, y3_v(0, -.05f, 0)), .6f, 0xFFE2B0, .2f * g, 1);
    }
    for (int i = 0; i < L.nlamps; ++i) {
        y3mat m = L.lit; m.emit = 5 * glow_of(&L.lamp[i]);
        y3v p = L.lamp[i].at;
        y3_draw(L.tube, y3_move(p.x, p.y, p.z), m.emit < 1 ? &L.dead : &m);
    }
    y3m gate = side_at(MAP - 2, MAP - 2, 1);
    y3v over = y3_point(&gate, y3_v(0, 2.42f, .12f));
    y3_draw(L.door, gate, &L.doorMat);
    // Знак читается из коридора: сетка букв лежит лицом к -z, поэтому разворачиваем.
    y3_draw(L.sign, y3_mm(y3_move(over.x, over.y, over.z), y3_roty(Y3_PI / 2)), &L.signMat);
    y3_lamp(y3_add(over, y3_v(-.9f, -.3f, 0)), 6, 0xFF4030, 1.6f);
    if (L.torch) y3_spot(y3_add(L.cam.pos, y3_v(0, -.2f, 0)), y3_cam_forward(&L.cam), .45f, 18, 0xF4F0E4, 6);
}
static void show_time(char* out, u64 cap, u32 ms) { yv_snprintf(out, cap, "%d:%02d,%d", (int)(ms / 60000), (int)(ms / 1000 % 60), (int)(ms / 100 % 10)); }
static void draw_map(void) {
    int s = y3a_px(8) > 3 ? y3a_px(8) : 3, x0 = y3g.w - MAP * s - y3a_px(24), y0 = y3a_px(56);
    yv_rect(x0 - s, y0 - s, (MAP + 2) * s, (MAP + 2) * s, 0x12161C);
    for (int y = 0; y < MAP; ++y) for (int x = 0; x < MAP;) {       // одинаковые клетки одним прямоугольником
        int from = x, kind = L.map[y][x];
        while (x < MAP && L.map[y][x] == kind) ++x;
        if (kind != WAY) yv_rect(x0 + from * s, y0 + y * s, (x - from) * s, s, kind == EXIT ? 0xE04030 : 0x5E7F68);
    }
    float px = (L.pos.x / CELL + .5f) * (float)s, py = (L.pos.z / CELL + .5f) * (float)s;
    int r = s / 2 > 1 ? s / 2 : 2;
    for (int i = 1; i <= 3; ++i) yv_rect(x0 + (int)(px + y3_sin(L.cam.yaw) * (float)(s * i) * .6f) - 1, y0 + (int)(py + y3_cos(L.cam.yaw) * (float)(s * i) * .6f) - 1, 2, 2, 0xF2B229);
    yv_rect(x0 + (int)px - r, y0 + (int)py - r, r * 2, r * 2, 0xF2B229);
}
static void hud(void) {
    int w = y3g.w, h = y3g.h, m = y3a_px(24);
    char t[96], v[24];
    u32 big = y3a_font(26, YV_W_BOLD), low = y3a_font(17, YV_W_MEDIUM);
    show_time(v, sizeof v, (u32)(L.played * 1000)); y3a_text(m, m, v, 0xFFE9BE, big, Y3A_LEFT);
    if (L.best) { show_time(v, sizeof v, L.best); yv_snprintf(t, sizeof t, "Рекорд: %s", v); y3a_text(w - m, m, t, 0xFFE9BE, low, Y3A_RIGHT); }
    if (L.showMap) draw_map();
    if (L.stats) { yv_snprintf(t, sizeof t, "%d кадров/с, %dx%d, треугольников %d", y3a.fps, w, h, y3g.drawn); y3a_text(m, h - m - y3a_px(16), t, 0xE8E8E8, low, Y3A_LEFT); }
    if (L.won) {
        static char rows[4][128];
        yv_strlcpy(rows[0], "Выход найден", 128);
        show_time(v, sizeof v, (u32)(L.played * 1000)); yv_snprintf(rows[1], 128, "Время: %s", v);
        show_time(v, sizeof v, L.best); yv_snprintf(rows[2], 128, "Лучшее: %s", v);
        yv_strlcpy(rows[3], "Enter: новый лабиринт", 128);
        y3a_panel(rows[0], 128, 4);
    } else if (!L.running) {
        static const char help[6][128] = { "Лабиринт НИИ", "Найди красную дверь с надписью ВЫХОД", "W A S D: идти, X: бегом, стрелки: повернуться",
            "Мышь: смотреть, Esc: отпустить её", "M: карта, F: фонарь, R: новый лабиринт", "Щёлкни или нажми Enter, чтобы войти" };
        y3a_panel(help[0], 128, 6);
    }
}
static void look(float dx, float dy) { L.cam.yaw += dx; L.cam.pitch = y3_clamp(L.cam.pitch - dy, -1.2f, 1.2f); }
static void events(void) {
    yv_event e;
    while (yv_poll(&e)) switch (e.type) {
        case YV_EV_CLOSE: yv_exit(); break;
        case YV_EV_KEYUP: y3a_key(&e); break;
        case YV_EV_KEY:
            y3a_key(&e);
            if (e.code == YV_KEY_ENTER) { if (L.won) new_maze(); L.running = 1; }
            if (!L.running && (yv_up((unsigned)e.x) || yv_down((unsigned)e.x))) L.running = 1;
            if (e.x == 'm') L.showMap = !L.showMap;
            if (e.x == 'f') L.torch = !L.torch;
            if (e.x == 'i') L.stats = !L.stats;
            if (e.x == 'r') new_maze();
            break;
        case YV_EV_CLICK:
            if (e.code != 0) break;
            if (L.won) new_maze();
            L.running = 1;
            if (!L.locked) L.locked = yv_mouse_lock(1) == 0;
            break;
        case YV_EV_MOVE: look((float)e.x * .0022f, (float)e.y * .0022f); break;
        case YV_EV_MOUSE:           // захватить мышь не дали: крутим, пока держат правую кнопку
            if (L.drag && (e.code & 2)) look((float)(e.x - L.mx) * .005f, (float)(e.y - L.my) * .005f);
            L.drag = (e.code & 2) != 0; L.mx = e.x; L.my = e.y;
            break;
        case YV_EV_UNLOCK: L.locked = 0; y3a_release(); break;
    }
}
static void start(void) {
    L.best = y3a_load(RECORD);
    L.showMap = 1;
    build();
    new_maze();
    L.cam.pos = y3_v(L.pos.x, EYE, L.pos.z);
}

#ifndef YV_HOST
__attribute__((section(".text.start"))) void _start(void) {
    y3a_open("Лабиринт НИИ", "Строю институт...");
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
