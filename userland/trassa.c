// ЫвакОС - "Трасса": гонка по зимней дороге на движке Ыграни (yv3d.h). Минута на заезд:
// газ, тормоз, руль. Грузовики объезжать, на обочине снег держит. Лучший пробег запоминается.
#include "yv3dapp.h"

enum { POINTS = 960, CHUNK = 12, CHUNKS = POINTS / CHUNK, TRUCKS = 14, FLAKES = 420, PUFFS = 120, PARTS = 9 };
#define STEP 5.f                // метров между точками оси дороги
#define ROAD 6.f                // полуширина асфальта
#define SHOULDER 8.6f           // дальше сугроб не пускает: столбы и деревья стоят за ним
#define TOP_SPEED 58.f          // м/с, это 209 км/ч
#define RACE 60.f
#define RECORD "trassa3d.rec"   // пробег в метрах; у прежней плоской Трассы были другие единицы

typedef struct { float x, y, z, yaw, curve; } Point;
typedef struct { float s, x, v; int color, passed; } Truck;
typedef struct { y3v p, v; float life, size; u32 color; } Puff;
enum { P_ASPHALT, P_PAINT, P_SNOW, P_FIR, P_CAP, P_BIRCH, P_FROST, P_POST, P_LAMP };

static struct {
    Point pt[POINTS];
    const y3mesh* chunk[CHUNKS][PARTS];
    y3mat mat[PARTS];
    const y3mesh *body, *glass, *trim, *wheel, *hub, *lights, *tails, *box, *cab, *under, *signals;
    y3mat red, dark, black, steel, head, tail, stop, truckMat[4], cabMat;
    Truck truck[TRUCKS];
    y3v flake[FLAKES];
    Puff puff[PUFFS]; int nextPuff;
    y3cam cam;
    float s, x, v, side, steer, camX, spin, shake, time, left, ds;
    int running, over, brake, passed, hits, stats;
    u32 best, meters;
} T;

// ---- дорога ----
static Point along(float s) {
    float f = y3_clamp(s / STEP, 0, POINTS - 2);
    int i = (int)f; f -= (float)i;
    const Point *a = &T.pt[i], *b = &T.pt[i + 1];
    Point r = { y3_mix(a->x, b->x, f), y3_mix(a->y, b->y, f), y3_mix(a->z, b->z, f), y3_mix(a->yaw, b->yaw, f), y3_mix(a->curve, b->curve, f) };
    return r;
}
static y3v place(const Point* p, float x, float y) { return y3_v(p->x + y3_cos(p->yaw) * x, p->y + y, p->z - y3_sin(p->yaw) * x); }
static float slope(float s) { return (along(s + 3).y - along(s - 3).y) / 6; }
static y3m stand(float s, float x, float turn) {
    Point p = along(s);
    y3v at = place(&p, x, 0);
    return y3_mm(y3_move(at.x, at.y, at.z), y3_mm(y3_roty(p.yaw + turn), y3_rotx(-slope(s))));
}
static void lay_road(void) {
    float x = 0, y = 0, z = 0, yaw = 0, curve = 0, want = 0, hill = 0, rise = 0;
    int left = 24;
    for (int i = 0; i < POINTS; ++i) {
        if (!left--) {
            // Участок: поворот туда или сюда, подъём или спуск. Далеко от общего направления дорога
            // не отворачивает, поэтому сама себя никогда не пересечёт.
            left = 16 + yv_rand() % 26;
            int k = yv_rand() % 5;
            want = k == 0 ? 0 : (k & 1 ? 1.f : -1.f) * (k > 2 ? .0085f : .0045f);
            if (y3_abs(yaw) > .5f) want = yaw > 0 ? -.007f : .007f;
            rise = (y3a_rnd() - .5f) * .13f;
            if (y3_abs(y) > 14) rise = y > 0 ? -.05f : .05f;
        }
        if (y3_abs(yaw) > .95f && want * yaw > 0) want = 0;
        curve += (want - curve) * .16f; hill += (rise - hill) * .12f;
        Point p = { x, y, z, yaw, curve };
        T.pt[i] = p;
        yaw += curve * STEP;
        x += y3_sin(yaw) * STEP; z += y3_cos(yaw) * STEP; y += hill * STEP;
    }
}
// Высота снега над полотном: бровка от снегоуборки, поле, вдали холмы.
static float snow(float s, float x) {
    float d = y3_abs(x) - ROAD, side = x > 0 ? 40.f : 0;
    if (d <= 0) return 0;
    float bank = d < 1.6f ? d * .42f : d < 4 ? .67f - (d - 1.6f) * .12f : .38f;
    float n = y3_fbm(s * .021f + side, d * .05f + side, 256, 5);
    return bank + y3_min(d * .06f, 1) * (n - .45f) * 2.2f + (d > 18 ? (d - 18) * (d - 18) * .0026f * (n + .2f) : 0);
}

// ---- постройка ----
static y3build B[PARTS];
static y3m foot(float s, float x) {
    Point p = along(s);
    y3v at = place(&p, x, snow(s, x) - .08f);
    return y3_mm(y3_move(at.x, at.y, at.z), y3_roty(y3a_rnd() * 6));
}
static void ribbon(y3build* b, int from, float x0, float x1, float uv, int every) {
    for (int i = from; i < from + CHUNK && i + 1 < POINTS; ++i) {
        if (every && (i & 1)) continue;
        const Point *a = &T.pt[i], *c = &T.pt[i + 1];
        float v0 = (float)i * STEP * uv, v1 = v0 + STEP * uv;
        y3v p[4] = { place(a, x0, 0), place(c, x0, 0), place(c, x1, 0), place(a, x1, 0) }, n = y3_v(0, 1, 0);
        u32 k = y3_vert(b, p[0], n, x0 * uv, v0);
        y3_vert(b, p[1], n, x0 * uv, v1); y3_vert(b, p[2], n, x1 * uv, v1); y3_vert(b, p[3], n, x1 * uv, v0);
        y3_tri(b, k, k + 1, k + 2); y3_tri(b, k, k + 2, k + 3);
    }
}
static void fields(y3build* b, int from) {
    static const float at[8] = { ROAD, ROAD + .8f, ROAD + 1.6f, ROAD + 4, 18, 32, 56, 96 };
    for (int side = -1; side <= 1; side += 2) {
        u32 first = (u32)b->mesh->nv;
        for (int i = from; i <= from + CHUNK; ++i) {
            int c = i < POINTS ? i : POINTS - 1;
            float s = (float)c * STEP;
            for (int k = 0; k < 8; ++k) {
                float x = at[k] * (float)side, e = .6f;
                // Нормаль по соседним высотам, иначе на стыке кусков видна складка.
                float dx = (snow(s, x + e) - snow(s, x - e)) / (2 * e), ds = (snow(s + 2, x) - snow(s - 2, x)) / 4 + slope(s);
                float cs = y3_cos(T.pt[c].yaw), sn = y3_sin(T.pt[c].yaw);
                if (k == 0) dx = .42f * (float)side;
                y3v n = y3_norm(y3_v(-dx * cs - ds * sn, 1, dx * sn - ds * cs));
                y3_vert(b, place(&T.pt[c], x, snow(s, x)), n, x * .22f, s * .22f);
            }
        }
        for (int i = 0; i < CHUNK; ++i)
            for (int k = 0; k < 7; ++k) {
                u32 a = first + (u32)(i * 8 + k), d = a + 8;
                if (side > 0) { y3_tri(b, a, d, d + 1); y3_tri(b, a, d + 1, a + 1); }
                else { y3_tri(b, a, d + 1, d); y3_tri(b, a, a + 1, d + 1); }
            }
    }
}
static void fir(y3m base) {
    B[P_BIRCH].m = base;
    y3_add_cyl(&B[P_BIRCH], .14f, .1f, 1, 5, 0);
    for (int k = 0; k < 3; ++k) {
        float r = 1.5f - (float)k * .4f, h = 2 - (float)k * .25f, y = .8f + (float)k * 1.15f;
        B[P_FIR].m = y3_mm(base, y3_move(0, y, 0)); y3_add_cyl(&B[P_FIR], r, 0, h, 7, 0);
        B[P_CAP].m = y3_mm(base, y3_move(0, y + h * .44f, 0)); y3_add_cyl(&B[P_CAP], r * .6f, 0, h * .6f, 7, 0);
    }
}
static void birch(y3m base) {
    B[P_BIRCH].m = base;
    y3_add_cyl(&B[P_BIRCH], .13f, .06f, 5.2f, 6, 0);
    static const float br[3][4] = { { 0, 5.1f, 0, 1.05f }, { .75f, 4.2f, .2f, .75f }, { -.6f, 3.9f, -.45f, .7f } };
    for (int i = 0; i < 3; ++i) {
        B[P_FROST].m = y3_mm(base, y3_mm(y3_move(br[i][0], br[i][1], br[i][2]), y3_scale(1, 1.25f, 1)));
        y3_add_sphere(&B[P_FROST], br[i][3], 7);
    }
}
static void lamp_post(float s) {
    Point p = along(s);
    y3v at = place(&p, ROAD + 3.6f, .35f);
    y3m base = y3_mm(y3_move(at.x, at.y, at.z), y3_roty(p.yaw));
    B[P_POST].m = base; y3_add_cyl(&B[P_POST], .1f, .07f, 7, 7, 0);
    B[P_POST].m = y3_mm(base, y3_move(-1.6f, 7, 0)); y3_add_box(&B[P_POST], 3.4f, .09f, .09f, 1);
    B[P_LAMP].m = y3_mm(base, y3_move(-3.1f, 6.93f, 0)); y3_add_box(&B[P_LAMP], .6f, .08f, .22f, 1);
}
static void build_chunk(int c) {
    int from = c * CHUNK;
    for (int i = 0; i < PARTS; ++i) B[i].m = y3_move(0, 0, 0);
    // Краска вырезана из асфальта, а не лежит поверх: вдали слои не мерцают.
    const float e = .16f, lane = 2;
    ribbon(&B[P_ASPHALT], from, -ROAD, -ROAD + .25f, .25f, 0); ribbon(&B[P_PAINT], from, -ROAD + .25f, -ROAD + .25f + e, 1, 0);
    ribbon(&B[P_ASPHALT], from, -ROAD + .25f + e, -lane - e / 2, .25f, 0);
    ribbon(&B[P_ASPHALT], from, -lane + e / 2, lane - e / 2, .25f, 0);
    ribbon(&B[P_ASPHALT], from, lane + e / 2, ROAD - .25f - e, .25f, 0);
    ribbon(&B[P_PAINT], from, ROAD - .25f - e, ROAD - .25f, 1, 0); ribbon(&B[P_ASPHALT], from, ROAD - .25f, ROAD, .25f, 0);
    for (int side = -1; side <= 1; side += 2) {
        float x = lane * (float)side;
        ribbon(&B[P_PAINT], from, x - e / 2, x + e / 2, 1, 1);
        for (int i = from + 1; i < from + CHUNK && i + 1 < POINTS; i += 2) {
            y3v n = y3_v(0, 1, 0);
            y3build* b = &B[P_ASPHALT];
            u32 k = y3_vert(b, place(&T.pt[i], x - e / 2, 0), n, 0, 0);
            y3_vert(b, place(&T.pt[i + 1], x - e / 2, 0), n, 0, 1); y3_vert(b, place(&T.pt[i + 1], x + e / 2, 0), n, .04f, 1); y3_vert(b, place(&T.pt[i], x + e / 2, 0), n, .04f, 0);
            y3_tri(b, k, k + 1, k + 2); y3_tri(b, k, k + 2, k + 3);
        }
    }
    fields(&B[P_SNOW], from);
    for (int i = 0; i < 12; ++i) {
        float s = ((float)from + y3a_rnd() * CHUNK) * STEP, d = y3a_rnd(), x = (ROAD + 6.5f + d * d * 44) * (i & 1 ? 1.f : -1.f), k = .8f + y3a_rnd() * .8f;
        y3m base = y3_mm(foot(s, x), y3_scale(k, k, k));
        if (i % 3 == 2) birch(base); else fir(base);
    }
    lamp_post(((float)from + 6) * STEP);
    for (int i = 0; i < PARTS; ++i) T.chunk[c][i] = y3_keep(&B[i]);
}

// ---- машины ---- нос смотрит вдоль z, колёса стоят на нуле
// Грань, повёрнутая лицом от точки in: порядок углов можно не помнить.
static void face(y3build* b, y3v p0, y3v p1, y3v p2, y3v p3, y3v in) {
    y3v n = y3_cross(y3_sub(p1, p0), y3_sub(p2, p0)), mid = y3_mul(y3_add(y3_add(p0, p1), y3_add(p2, p3)), .25f);
    if (y3_dot(n, y3_sub(mid, in)) < 0) { y3v t = p1; p1 = p3; p3 = t; }
    y3_quad(b, p0, p1, p2, p3, 1, 1);
}
// Кузов по боковому виду: точки (z, y) по кругу, полуширина у каждой своя.
static void hull(y3build* b, const float (*p)[3], int n, y3v in) {
    for (int i = 0; i < n; ++i) {
        const float *a = p[i], *c = p[(i + 1) % n];
        face(b, y3_v(-a[2], a[1], a[0]), y3_v(a[2], a[1], a[0]), y3_v(c[2], c[1], c[0]), y3_v(-c[2], c[1], c[0]), in);
        for (int side = -1; side <= 1; side += 2) {
            float k = (float)side;
            y3v mid = y3_v(0, in.y, in.z); mid.x = k * .5f * (a[2] + c[2]);
            face(b, y3_v(k * a[2], a[1], a[0]), y3_v(k * c[2], c[1], c[0]), mid, mid, y3_v(0, in.y, in.z));
        }
    }
}
static void box(y3build* b, float x, float y, float z, float w, float h, float d) { b->m = y3_move(x, y, z); y3_add_box(b, w, h, d, 1); }
static const y3mesh* pair(float x, float y, float z, float w, float h, float d) {
    y3build b = y3_new(48, 24);
    box(&b, -x, y, z, w, h, d); box(&b, x, y, z, w, h, d);
    return y3_done(&b);
}
static y3mat paint(u32 color, float gloss, float emit) { y3mat m = { color, 0, 1, gloss, emit, 0 }; return m; }
static void build_cars(void) {
    static const float low[8][3] = { { -2.05f, .36f, .8f }, { -2.1f, .62f, .84f }, { -2, .9f, .8f }, { -1.2f, .96f, .82f }, { .85f, .93f, .82f }, { 1.95f, .78f, .76f }, { 2.08f, .56f, .8f }, { 2, .36f, .78f } };
    static const float top[4][3] = { { -1.5f, .9f, .76f }, { -1.08f, 1.36f, .6f }, { .1f, 1.4f, .6f }, { .92f, .9f, .76f } };
    static const float roof[4][3] = { { -1.1f, 1.33f, .61f }, { -1, 1.42f, .58f }, { .02f, 1.45f, .58f }, { .14f, 1.37f, .61f } };
    y3build b = y3_new(200, 160); b.m = y3_move(0, 0, 0);
    hull(&b, low, 8, y3_v(0, .65f, 0)); hull(&b, roof, 4, y3_v(0, 1.39f, -.48f));
    for (int s = -1; s <= 1; s += 2) box(&b, (float)s * .9f, .98f, .55f, .16f, .1f, .12f);        // зеркала
    T.body = y3_done(&b);
    b = y3_new(80, 60); b.m = y3_move(0, 0, 0); hull(&b, top, 4, y3_v(0, 1.1f, -.4f)); T.glass = y3_done(&b);
    b = y3_new(100, 60);
    box(&b, 0, .42f, -2.12f, 1.62f, .14f, .1f); box(&b, 0, .42f, 2.1f, 1.56f, .14f, .1f); box(&b, 0, .66f, -2.1f, .5f, .13f, .04f);   // бамперы и номер
    T.trim = y3_done(&b);
    b = y3_new(200, 200); b.m = y3_mm(y3_rotz(Y3_PI / 2), y3_move(0, -.12f, 0)); y3_add_cyl(&b, .33f, .33f, .24f, 16, 1); T.wheel = y3_done(&b);
    b = y3_new(200, 200); b.m = y3_mm(y3_rotz(Y3_PI / 2), y3_move(0, -.13f, 0)); y3_add_cyl(&b, .17f, .17f, .26f, 6, 1); T.hub = y3_done(&b);
    T.lights = pair(.58f, .64f, 2.02f, .3f, .14f, .1f); T.tails = pair(.6f, .74f, -2.08f, .3f, .12f, .06f);

    b = y3_new(400, 300);
    box(&b, 0, 2.35f, -.9f, 2.4f, 2.5f, 5.4f);
    T.box = y3_done(&b);
    b = y3_new(100, 60); box(&b, 0, 1.7f, 2.75f, 2.3f, 1.9f, 1.5f); box(&b, 0, 2.75f, 2.5f, 1.9f, .25f, .9f); T.cab = y3_done(&b);
    b = y3_new(900, 900);
    box(&b, 0, .88f, 0, 1.2f, .3f, 6.6f); box(&b, 0, .62f, -3.55f, 2.3f, .16f, .12f); box(&b, 0, 2.05f, 3.51f, 2, .75f, .03f);
    for (int i = 0; i < 6; ++i) {
        b.m = y3_mm(y3_move(i & 1 ? .95f : -.95f, .5f, i < 2 ? 2.6f : i < 4 ? -1.5f : -2.7f), y3_mm(y3_rotz(Y3_PI / 2), y3_move(0, -.17f, 0)));
        y3_add_cyl(&b, .5f, .5f, .34f, 14, 1);
    }
    T.under = y3_done(&b);
    T.signals = pair(1, .8f, -3.63f, .34f, .16f, .05f);
    T.red = paint(0xC4141E, 1, 0); T.dark = paint(0x1A2532, 1.3f, 0); T.black = paint(0x202226, .2f, 0); T.steel = paint(0xB8BEC4, 1, 0);
    T.head = paint(0xFFF2CC, 0, 4); T.tail = paint(0xFF2418, 0, 2.2f); T.stop = paint(0xFF3020, 0, 5); T.cabMat = paint(0xE9E4D8, .7f, 0);
    static const u32 cargo[4] = { 0x3E6E50, 0x40608C, 0xB4823C, 0x86443C };
    for (int i = 0; i < 4; ++i) { T.truckMat[i] = paint(cargo[i], .3f, 0); T.truckMat[i].tex = y3_texture(Y3_PLATES, 7, 0xE4E4E4, 0xB8B0A8, 40); T.truckMat[i].uv = .4f; }
}
// Асфальт: ровная каменная крошка с пятнами.
static const y3tex* asphalt(void) {
    const int bits = 8, n = 1 << bits;
    y3tex* t = y3_tex_new(bits);
    for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
        float grain = (float)(y3_hash((u32)x, (u32)y, 9) & 255) / 255, big = y3_fbm((float)x / 32, (float)y / 32, 8, 21);
        t->lv[0][y * n + x] = y3_tint(0x747982, .72f + big * .34f + (grain > .93f ? .3f : grain * .12f));
    }
    y3_tex_done(t);
    return t;
}
static void build(void) {
    static const u32 color[PARTS] = { 0xFFFFFF, 0xF4F0E4, 0xF6F9FF, 0x2C5140, 0xF2F7FF, 0xD9D4C8, 0xDCE6F2, 0x4A5058, 0xFFD9A0 };
    for (int i = 0; i < PARTS; ++i) T.mat[i] = paint(color[i], i == P_ASPHALT ? .35f : .05f, 0);
    T.mat[P_ASPHALT].tex = asphalt();
    T.mat[P_SNOW].tex = y3_texture(Y3_SNOW, 8, 0xFFFFFF, 0xDCE6F2, 16);
    T.mat[P_ASPHALT].flags = T.mat[P_PAINT].flags = T.mat[P_SNOW].flags = Y3_NOSHADOW;
    T.mat[P_LAMP].emit = 4;
    build_cars();
    lay_road();
    for (int i = 0; i < PARTS; ++i) B[i] = y3_new(4000, 4000);
    for (int i = 0; i < CHUNKS; ++i) build_chunk(i);
}

// ---- заезд ----
static float lane_x(void) { return (float)(yv_rand() % 3 - 1) * 4; }
static void send_truck(int i, float s) {
    Truck* t = &T.truck[i];
    t->s = s; t->x = lane_x(); t->v = 13 + y3a_rnd() * 11; t->color = yv_rand() & 3; t->passed = 0;
}
static void restart(void) {
    T.s = 20; T.x = 0; T.v = T.side = T.steer = T.camX = T.shake = 0;
    T.left = RACE; T.over = T.brake = T.passed = T.hits = 0; T.meters = 0;
    for (int i = 0; i < TRUCKS; ++i) send_truck(i, 110 + (float)i * 46 + y3a_rnd() * 20);
    for (int i = 0; i < PUFFS; ++i) T.puff[i].life = 0;
}
static void puff(y3v p, y3v v, float life, float size, u32 color) {
    Puff q = { p, v, life, size, color };
    T.puff[T.nextPuff] = q; T.nextPuff = (T.nextPuff + 1) % PUFFS;
}
static void hit_trucks(void) {
    for (int i = 0; i < TRUCKS; ++i) {
        Truck* t = &T.truck[i];
        float ds = t->s - T.s, dx = T.x - t->x;
        if (y3_abs(ds) > 5.7f || y3_abs(dx) > 2.02f) continue;
        Point p = along(T.s + 2);
        for (int k = 0; k < 14; ++k) puff(place(&p, T.x + (y3a_rnd() - .5f) * 1.6f, .7f), y3_v((y3a_rnd() - .5f) * 7, y3a_rnd() * 4, (y3a_rnd() - .5f) * 7), .7f, .05f, 0xFFB040);
        if (T.shake < .1f) ++T.hits;
        T.shake = .7f;
        if (y3_abs(ds) > 4.6f && T.v > t->v) { T.v = t->v * .55f; T.s = t->s - 5.8f; }      // догнали: встали за ним
        else { T.side = dx > 0 ? 6 : -6; T.x = t->x + (dx > 0 ? 2.05f : -2.05f); T.v *= .82f; }   // притёрлись боком
    }
}
static void step(float dt) {
    T.time += dt; T.ds = 0;
    int up = y3k.arrow[2] || y3k.key['w'], down = y3k.arrow[3] || y3k.key['s'] || y3k.key[' '];
    float turn = (float)((y3k.arrow[1] || y3k.key['d']) - (y3k.arrow[0] || y3k.key['a']));
    if (!T.running || T.over) { up = 0; down = T.over; turn = 0; }
    T.brake = down;
    if (up) T.v += (17 * (1 - T.v / (TOP_SPEED + 4)) + 1.2f) * dt; else T.v -= 3.5f * dt;
    if (down) T.v -= (T.over ? 16 : 30) * dt;
    int off = y3_abs(T.x) > ROAD - .3f;
    if (off && T.v > 15) T.v -= (T.v - 15) * 1.3f * dt;
    T.v = y3_clamp(T.v, 0, TOP_SPEED);
    T.steer += (turn - T.steer) * y3_min(dt * 7, 1);
    float want = T.steer * (T.v < 20 ? T.v * .42f : 8.4f + (T.v - 20) * .1f);
    T.side += (want - T.side) * y3_min(dt * (off ? 3 : 6), 1);
    Point here = along(T.s);
    T.x += (T.side - here.curve * T.v * T.v * .3f) * dt;            // на повороте уносит наружу
    if (y3_abs(T.x) > SHOULDER) { T.x = T.x > 0 ? SHOULDER : -SHOULDER; T.side = 0; T.v *= 1 - y3_min(dt * 1.5f, 1); }
    T.ds = T.v * dt; T.s += T.ds;
    if (T.s > (POINTS - 90) * STEP) T.s = (POINTS - 90) * STEP;
    T.spin += T.ds / .33f; if (T.spin > 2 * Y3_PI) T.spin -= 2 * Y3_PI * (float)y3_floor(T.spin / (2 * Y3_PI));
    T.camX += (T.x * .82f - T.camX) * y3_min(dt * 5, 1);
    if (T.shake > 0) T.shake = y3_max(T.shake - dt, 0);
    if (T.running) for (int i = 0; i < TRUCKS; ++i) {
        Truck* t = &T.truck[i];
        t->s += t->v * dt;
        for (int k = 0; k < TRUCKS; ++k) {                          // за медленным соседом притормаживают
            const Truck* o = &T.truck[k];
            if (k != i && o->x == t->x && o->s > t->s && o->s - t->s < 14) t->v = y3_min(t->v, o->v);
        }
        if (!t->passed && t->s < T.s - 5) { t->passed = 1; if (!T.over) ++T.passed; }
        if (t->s < T.s - 45) send_truck(i, T.s + 330 + y3a_rnd() * 260);
        if (t->s > T.s + 700) send_truck(i, T.s + 330 + y3a_rnd() * 200);
    }
    if (T.running) hit_trucks();
    if (T.running && !T.over) {
        T.meters = (u32)(T.s - 20);
        T.left -= dt;
        if (T.left <= 0) { T.left = 0; T.over = 1; if (T.meters > T.best) { T.best = T.meters; y3a_save(RECORD, T.best); } }
    }
    // Снежная пыль из-под колёс: на обочине облаком, на асфальте чуть-чуть.
    if (T.v > 6 && y3a_rnd() < dt * (off ? 90 : 18)) {
        Point p = along(T.s - 1.8f);
        y3v at = place(&p, T.x + (yv_rand() & 1 ? .8f : -.8f), .2f);
        puff(at, y3_v((y3a_rnd() - .5f) * 2, .8f + y3a_rnd(), T.v * .35f), off ? .8f : .5f, off ? .7f : .35f, 0xFFFFFF);
    }
    for (int i = 0; i < PUFFS; ++i) {
        Puff* p = &T.puff[i];
        if (p->life <= 0) continue;
        p->life -= dt; p->p = y3_add(p->p, y3_mul(p->v, dt));
        if (p->size < .1f) p->v.y -= 9 * dt;
    }
}

// ---- картинка ----
static void draw_car(void) {
    float tilt = T.steer * y3_min(T.v / 40, 1), jolt = T.shake > 0 ? y3_sin(T.time * 55) * T.shake * .06f : 0;
    y3m at = y3_mm(stand(T.s, T.x, y3_clamp(T.side / y3_max(T.v, 12), -.3f, .3f)), y3_move(0, y3_abs(jolt), 0));
    y3m body = y3_mm(at, y3_rotz(-tilt * .045f + jolt));
    y3_draw(T.body, body, &T.red); y3_draw(T.glass, body, &T.dark); y3_draw(T.trim, body, &T.steel);
    y3_draw(T.lights, body, &T.head); y3_draw(T.tails, body, T.brake ? &T.stop : &T.tail);
    for (int i = 0; i < 4; ++i) {
        y3m w = y3_mm(at, y3_mm(y3_move(i & 1 ? .8f : -.8f, .33f, i & 2 ? 1.28f : -1.28f), y3_mm(y3_roty(i & 2 ? T.steer * .3f : 0), y3_rotx(T.spin))));
        y3_draw(T.wheel, w, &T.black); y3_draw(T.hub, w, &T.steel);
    }
    y3v nose = y3_point(&at, y3_v(0, .7f, 2.1f)), ahead = y3_point(&at, y3_v(0, -.1f, 14));
    y3_spot(nose, y3_sub(ahead, nose), .5f, 48, 0xFFEBC4, 7);
    if (T.brake) for (int s = -1; s <= 1; s += 2) y3_glow(y3_point(&at, y3_v((float)s * .6f, .74f, -2.2f)), .5f, 0xFF3020, .5f, 1);
}
static void scene(int w, int h) {
    float back = 6.4f + T.v * .012f;
    Point eye = along(T.s - back), look = along(T.s + 9);
    T.cam.pos = place(&eye, T.camX, 2.35f + (T.shake > 0 ? y3_sin(T.time * 47) * T.shake * .09f : 0));
    // Камера не ныряет под холм, который остался за спиной.
    T.cam.pos.y = y3_max(T.cam.pos.y, along(T.s).y + 1.9f);
    y3v to = y3_sub(place(&look, T.x * .9f, .75f), T.cam.pos);
    float flat = y3_sqrt(to.x * to.x + to.z * to.z);
    T.cam.yaw = y3_mix(eye.yaw, look.yaw, .5f) + y3_clamp((T.x - T.camX) * .03f, -.1f, .1f);
    T.cam.pitch = to.y / flat; T.cam.fov = 1 + T.v * .0038f;
    y3_begin(w, h, &T.cam);
    y3_sky(0x34508C, 0xF0B48E, 210);
    y3_ambient(0x6A6474, 0x8CA2CC, .8f);
    Point mid = along(T.s + 20);
    y3_sun(y3_v(.72f, -.38f, .42f), 0xFFC890, 2.7f, y3_v(mid.x, mid.y, mid.z), 42);
    int c0 = (int)((T.s - 20) / (STEP * CHUNK));
    for (int c = c0 < 0 ? 0 : c0; c < c0 + 9 && c < CHUNKS; ++c) {
        for (int i = 0; i < PARTS; ++i) if (T.chunk[c][i]) y3_draw(T.chunk[c][i], y3_move(0, 0, 0), &T.mat[i]);
        Point p = along(((float)(c * CHUNK) + 6) * STEP);
        y3v at = place(&p, ROAD + .5f, 7.2f);
        if (c < c0 + 4) y3_lamp(at, 13, 0xFFC078, 5);
        y3_glow(at, 1.1f, 0xFFB868, .5f, 1);
    }
    for (int i = 0; i < TRUCKS; ++i) {
        const Truck* t = &T.truck[i];
        if (t->s < T.s - 40 || t->s > T.s + 420) continue;
        y3m m = stand(t->s, t->x, 0);
        y3_draw(T.box, m, &T.truckMat[t->color]); y3_draw(T.cab, m, &T.cabMat); y3_draw(T.under, m, &T.black); y3_draw(T.signals, m, &T.tail);
        for (int s = -1; s <= 1; s += 2) y3_glow(y3_point(&m, y3_v((float)s, .8f, -3.7f)), .45f, 0xFF3020, .4f, 1);
    }
    draw_car();
    y3v c = y3_add(T.cam.pos, y3_mul(y3_cam_forward(&T.cam), 13));
    for (int i = 0; i < FLAKES; ++i) {                 // снег висит в коробке 30 м, которая едет вместе с нами
        y3v p = T.flake[i];
        p.y -= T.time * (1 + (float)(i & 7) * .1f);
        float *a = &p.x, *o = &c.x;
        for (int k = 0; k < 3; ++k) { float d = (a[k] - o[k]) / 30 + .5f; a[k] = o[k] + (d - (float)y3_floor(d) - .5f) * 30; }
        y3_glow(p, .03f + (float)(i & 3) * .008f, 0xFFFFFF, .85f, 0);
    }
    for (int i = 0; i < PUFFS; ++i) {
        const Puff* p = &T.puff[i];
        if (p->life > 0) y3_glow(p->p, p->size < .1f ? p->size : p->size * (1.5f - p->life), p->color, p->size < .1f ? 1 : p->life * .5f, p->size < .1f);
    }
}
static void hud(void) {
    int w = y3g.w, h = y3g.h, m = y3a_px(24);
    char t[96];
    u32 big = y3a_font(44, YV_W_BOLD), mid = y3a_font(22, YV_W_BOLD), low = y3a_font(17, YV_W_MEDIUM);
    yv_snprintf(t, sizeof t, "%d", (int)(T.v * 3.6f));
    y3a_text(w - m - y3a_px(66), h - m - y3a_px(56), t, 0xFFFFFF, big, Y3A_RIGHT);
    y3a_text(w - m, h - m - y3a_px(30), "км/ч", 0xFFE9BE, low, Y3A_RIGHT);
    int bw = y3a_px(220), bh = y3a_px(6);
    yv_rect(w - m - bw, h - m, bw, bh, 0x2A3444);
    yv_rect(w - m - bw, h - m, (int)((float)bw * T.v / TOP_SPEED), bh, T.v > TOP_SPEED * .85f ? 0xF2B229 : 0x5BD497);
    yv_snprintf(t, sizeof t, "%d м", (int)T.meters); y3a_text(m, m, t, 0xFFE9BE, mid, Y3A_LEFT);
    yv_snprintf(t, sizeof t, "Обгонов: %d", T.passed); y3a_text(m, m + y3a_px(32), t, 0xFFFFFF, low, Y3A_LEFT);
    if (T.best) { yv_snprintf(t, sizeof t, "Рекорд: %d м", (int)T.best); y3a_text(w - m, m, t, 0xFFE9BE, low, Y3A_RIGHT); }
    yv_snprintf(t, sizeof t, "%d", (int)(T.left + .99f)); y3a_text(w / 2, m - y3a_px(6), t, T.left < 10 ? 0xFF7058 : 0xFFFFFF, big, Y3A_CENTER);
    if (T.stats) { yv_snprintf(t, sizeof t, "%d кадров/с, %dx%d, треугольников %d", y3a.fps, w, h, y3g.drawn); y3a_text(m, h - m - y3a_px(10), t, 0xE8E8E8, low, Y3A_LEFT); }
    static char rows[5][128];
    if (!T.running) {
        static const char help[5][128] = { "Трасса", "Минута на заезд: проехать как можно дальше", "Стрелки или W A S D: газ, тормоз, руль",
            "На обочине снег держит, за грузовиком не разгонишься", "Нажми газ, чтобы тронуться" };
        y3a_panel(help[0], 128, 5);
    } else if (T.over && T.v < 1) {
        yv_strlcpy(rows[0], "Финиш", 128);
        yv_snprintf(rows[1], 128, "Проехал %d м", (int)T.meters);
        yv_snprintf(rows[2], 128, "Обгонов: %d, ударов: %d", T.passed, T.hits);
        yv_snprintf(rows[3], 128, T.meters >= T.best ? "Это новый рекорд" : "Рекорд: %d м", (int)T.best);
        yv_strlcpy(rows[4], "Enter: ещё заезд", 128);
        y3a_panel(rows[0], 128, 5);
    }
}
static void events(void) {
    yv_event e;
    while (yv_poll(&e)) {
        if (e.type == YV_EV_CLOSE) yv_exit();
        if (e.type == YV_EV_KEY || e.type == YV_EV_KEYUP) y3a_key(&e);
        if (e.type != YV_EV_KEY) continue;
        if (!T.running && (yv_up((unsigned)e.x) || e.code == YV_KEY_ENTER)) T.running = 1;
        else if (T.over && e.code == YV_KEY_ENTER) restart();
        if (e.x == 'i') T.stats = !T.stats;
        if (e.x == 'r') restart();
    }
}
static void start(void) {
    T.best = y3a_load(RECORD);
    build();
    for (int i = 0; i < FLAKES; ++i) T.flake[i] = y3_v(y3a_rnd() * 30, y3a_rnd() * 30, y3a_rnd() * 30);
    restart();
}

#ifndef YV_HOST
__attribute__((section(".text.start"))) void _start(void) {
    y3a_open("Трасса", "Чищу дорогу от снега...");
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
