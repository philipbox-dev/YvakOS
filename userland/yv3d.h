// ЫвакОС - Ыграни (Ygrani), 3D-движок для программ кольца 3. Всё считает процессор,
// видеокарта не нужна: SSE2 по четыре точки сразу и все свободные ядра.
//
// Кадр:
//   y3_init(1280, 720);                    один раз
//   y3_begin(ширина, высота, камера);      начать кадр
//   y3_draw(сетка, матрица, материал);     сколько угодно раз
//   y3_end();                              посчитать и показать
//
// Как устроено. Экран режется на плитки 64x64. Для плитки сначала находится, какой
// треугольник виден в каждой точке (глубина и номер), и только потом видимое красится:
// закрытое соседями не стоит ничего. Свет по точкам: солнце с тенями, до 32 ламп, блики,
// дымка. Цвет считается в линейном виде и переводится в экранный в самом конце.
//
// Собирать с SSE2: имя программы в USER_FP_PROGS (Makefile). Оси: x вправо, y вверх,
// z вперёд. Расстояния в метрах, углы в радианах.
#ifndef YV3D_H
#define YV3D_H
#pragma clang diagnostic ignored "-Wunused-function"     // программа берёт из движка, что ей надо
#include "yvakos.h"

typedef float y3f __attribute__((vector_size(16)));
typedef int   y3i __attribute__((vector_size(16)));

typedef struct { float x, y, z; } y3v;
typedef struct { float m[12]; } y3m;             // строки 3x4: поворот с масштабом и сдвиг
typedef struct { y3v p, n; float u, v; } y3vert;
typedef struct { y3vert* v; u32* i; int nv, ni; y3v c, half; float r; } y3mesh;   // c и half - ящик вокруг сетки, r - шар
typedef struct { int bits, mips; u32* lv[12]; } y3tex;                      // квадрат 2^bits
typedef struct {
    u32 color;             // 0xRRGGBB, умножается на текстуру
    const y3tex* tex;      // 0 - без текстуры
    float uv;              // во сколько раз чаще повторять текстуру
    float gloss;           // блик: 0 нет, 1 сильный
    float emit;            // светится сам: 0 нет, 1 своим цветом, больше - ярче
    int flags;
} y3mat;
#define Y3_TWOSIDED  1     // видно с обеих сторон
#define Y3_NOSHADOW  2     // не отбрасывает тень
typedef struct { y3v pos; float yaw, pitch, fov; } y3cam;   // fov по вертикали
typedef struct { y3v lo, hi; } y3box;

#define Y3_TILE 64
enum { Y3_MAX_ITEMS = 4096, Y3_MAX_VERTS = 160000, Y3_MAX_TRIS = 60000, Y3_MAX_NODES = 400000,
       Y3_MAX_LIGHTS = 32, Y3_ITEM_LIGHTS = 8, Y3_MAX_SPRITES = 4096, Y3_SHADOW = 1024,
       Y3_MAX_WORKERS = 15, Y3_MAX_JOBS = 8192 };

// ---- числа ----
static inline float y3_sqrt(float v) { return __builtin_sqrtf(v); }
static inline float y3_abs(float v) { return v < 0 ? -v : v; }
static inline float y3_min(float a, float b) { return a < b ? a : b; }
static inline float y3_max(float a, float b) { return a > b ? a : b; }
static inline float y3_clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline float y3_mix(float a, float b, float t) { return a + (b - a) * t; }
static inline int   y3_floor(float v) { int i = (int)v; return i - (v < (float)i); }
#define Y3_PI 3.14159265f
static inline float y3_sin(float a) {
    a -= (float)y3_floor(a * (1 / (2 * Y3_PI)) + 0.5f) * (2 * Y3_PI);
    if (a > Y3_PI / 2) a = Y3_PI - a;
    if (a < -Y3_PI / 2) a = -Y3_PI - a;
    float s = a * a;
    return a * (1 + s * (-1.6666654611e-1f + s * (8.3321608736e-3f + s * -1.9515295891e-4f)));
}
static inline float y3_cos(float a) { return y3_sin(a + Y3_PI / 2); }

// ---- векторы и матрицы ----
static inline y3v y3_v(float x, float y, float z) { y3v r = { x, y, z }; return r; }
static inline y3v y3_add(y3v a, y3v b) { return y3_v(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline y3v y3_sub(y3v a, y3v b) { return y3_v(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline y3v y3_mul(y3v a, float k) { return y3_v(a.x * k, a.y * k, a.z * k); }
static inline float y3_dot(y3v a, y3v b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline y3v y3_cross(y3v a, y3v b) { return y3_v(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static inline float y3_len(y3v a) { return y3_sqrt(y3_dot(a, a)); }
static inline y3v y3_norm(y3v a) { float l = y3_len(a); return l > 1e-12f ? y3_mul(a, 1 / l) : y3_v(0, 1, 0); }
static inline y3m y3_move(float x, float y, float z) { y3m r = { { 1, 0, 0, x, 0, 1, 0, y, 0, 0, 1, z } }; return r; }
static inline y3m y3_scale(float x, float y, float z) { y3m r = { { x, 0, 0, 0, 0, y, 0, 0, 0, 0, z, 0 } }; return r; }
static inline y3m y3_rotx(float a) { float s = y3_sin(a), c = y3_cos(a); y3m r = { { 1, 0, 0, 0, 0, c, -s, 0, 0, s, c, 0 } }; return r; }
static inline y3m y3_roty(float a) { float s = y3_sin(a), c = y3_cos(a); y3m r = { { c, 0, s, 0, 0, 1, 0, 0, -s, 0, c, 0 } }; return r; }
static inline y3m y3_rotz(float a) { float s = y3_sin(a), c = y3_cos(a); y3m r = { { c, -s, 0, 0, s, c, 0, 0, 0, 0, 1, 0 } }; return r; }
// a * b: сначала действует b, потом a.
static inline y3m y3_mm(y3m a, y3m b) {
    y3m r;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j)
            r.m[i * 4 + j] = a.m[i * 4] * b.m[j] + a.m[i * 4 + 1] * b.m[4 + j] + a.m[i * 4 + 2] * b.m[8 + j] + (j == 3 ? a.m[i * 4 + 3] : 0);
    return r;
}
static inline y3v y3_point(const y3m* m, y3v p) {
    return y3_v(m->m[0] * p.x + m->m[1] * p.y + m->m[2] * p.z + m->m[3],
                m->m[4] * p.x + m->m[5] * p.y + m->m[6] * p.z + m->m[7],
                m->m[8] * p.x + m->m[9] * p.y + m->m[10] * p.z + m->m[11]);
}
static inline y3v y3_cam_forward(const y3cam* c) {
    float cp = y3_cos(c->pitch);
    return y3_v(y3_sin(c->yaw) * cp, y3_sin(c->pitch), y3_cos(c->yaw) * cp);
}

// ---- состояние движка ----
typedef struct { float wx, wy, wz, nx, ny, nz, u, v, cx, cy, cz, pad; } y3tv;      // вершина в мире и в камере
typedef struct {
    float a[3], b[3], c[3];                 // рёбра: a*x + b*y + c > 0 внутри
    float w[3], u[3], v[3], nx[3], ny[3], nz[3];      // плоскости величин, делённых на глубину
    int item, back;
    float x0, x1, y0, y1;
} y3tri;
typedef struct { const y3mesh* mesh; y3m m; y3mat mat; int base, seen, nl; u8 l[Y3_ITEM_LIGHTS]; } y3item;
typedef struct { y3v p, dir; float r, inv, cone; float col[3]; } y3light;           // cone < -1: светит во все стороны
typedef struct { float x, y, z, r; u32 color; float alpha; int add; } y3sprite;     // уже на экране
typedef struct { u32 tri, next; } y3node;
typedef struct { int item, from, to; } y3job;
typedef struct { float z[Y3_TILE * Y3_TILE]; u32 id[Y3_TILE * Y3_TILE]; } y3tilebuf;

typedef struct {
    int maxw, maxh, w, h, tw, th;
    u32 *px, *tmp;
    y3cam cam; y3v R, U, F; float f, ox, oy;
    y3item* items; int nitems;
    y3tv* tv; int ntv;
    y3tri* tris; u32 ntris;
    y3node* nodes; u32 nnodes;
    u32 *head, *shead;
    y3light lights[Y3_MAX_LIGHTS]; int nlights;
    y3sprite* spr; int nspr;
    y3job* jobs; int njobs;
    float* shadow;
    float amb0[3], amb1[3], fog[3], sky[3], fogk;
    float sunc[3]; y3v sun, sx, sy, scen; float srad; int sunOn;
    int aa;
    y3tilebuf* tb;
    // работники
    int workers;
    void (*fn[4])(int, int); u32 n[4];
    volatile u64 grab; volatile u32 done, seq, asleep;
    u8 *pool; u64 left;
    int drawn;                 // треугольников в последнем кадре
} y3state;
static y3state y3g;

// ---- память ----
static void* y3_alloc(u64 bytes) {
    bytes = (bytes + 63) & ~63ul;
    if (bytes > y3g.left) {
        u64 want = bytes > (1u << 20) ? bytes : 1u << 20;
        u8* p = (u8*)yv_grow(want);
        if (!p) { yv_print("yv3d: не хватило памяти\n", 42); yv_exit(); }
        if (want - bytes < y3g.left) return p;      // остаток старого куска больше: его и бережём
        y3g.pool = p; y3g.left = want;
    }
    void* r = y3g.pool; y3g.pool += bytes; y3g.left -= bytes;
    return r;
}

// ---- работа на всех ядрах ----
// Счётчик хранит номер задания в старшей половине: опоздавший работник не возьмёт
// чужую часть, даже если задание уже сменилось.
static void y3_help(int who) {
    for (;;) {
        u64 g = __atomic_fetch_add(&y3g.grab, 1, __ATOMIC_ACQ_REL);
        u32 k = (u32)(g >> 32) & 3, i = (u32)g;
        if (i >= y3g.n[k]) return;
        y3g.fn[k]((int)i, who);
        __atomic_fetch_add(&y3g.done, 1, __ATOMIC_RELEASE);
    }
}
static void y3_worker(void* arg) {
    int who = (int)(long)arg;
    u32 seen = 0;
    for (;;) {
        u32 s = 0;
        for (int i = 0; i < 3000; ++i) {
            s = __atomic_load_n(&y3g.seq, __ATOMIC_ACQUIRE);
            if (s != seen) break;
            asm volatile("pause");
        }
        if (s == seen) {
            __atomic_fetch_add(&y3g.asleep, 1, __ATOMIC_SEQ_CST);
            yv_wait_on((u32*)&y3g.seq, seen, 1000);
            __atomic_fetch_sub(&y3g.asleep, 1, __ATOMIC_SEQ_CST);
            continue;
        }
        seen = s;
        y3_help(who);
    }
}
static void y3_par(void (*fn)(int, int), int n) {
    if (n <= 0) return;
    u32 s = y3g.seq + 1;
    y3g.fn[s & 3] = fn;
    y3g.n[s & 3] = (u32)n;
    __atomic_store_n(&y3g.done, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&y3g.grab, (u64)s << 32, __ATOMIC_RELEASE);
    __atomic_store_n(&y3g.seq, s, __ATOMIC_SEQ_CST);
    if (n > 1 && __atomic_load_n(&y3g.asleep, __ATOMIC_SEQ_CST)) yv_wake((u32*)&y3g.seq, Y3_MAX_WORKERS);
    y3_help(0);
    while (__atomic_load_n(&y3g.done, __ATOMIC_ACQUIRE) < (u32)n) asm volatile("pause");
}

static void y3_rgb(u32 c, float k, float* out) {      // экранный цвет в линейный
    for (int i = 0; i < 3; ++i) { float v = (float)((c >> (16 - i * 8)) & 255) / 255; out[i] = v * v * k; }
}

// ---- настройка ----
// Наибольший размер кадра. Дальше y3_begin принимает любой не больше этого.
static void y3_init(int maxw, int maxh) {
    y3g.maxw = maxw; y3g.maxh = maxh;
    int tiles = ((maxw + 63) / 64) * ((maxh + 63) / 64);
    y3g.px = (u32*)y3_alloc((u64)maxw * maxh * 4);
    y3g.tmp = (u32*)y3_alloc((u64)maxw * maxh * 4);
    y3g.items = (y3item*)y3_alloc(sizeof(y3item) * Y3_MAX_ITEMS);
    y3g.tv = (y3tv*)y3_alloc(sizeof(y3tv) * Y3_MAX_VERTS);
    y3g.tris = (y3tri*)y3_alloc(sizeof(y3tri) * (Y3_MAX_TRIS + 1));
    y3g.nodes = (y3node*)y3_alloc(sizeof(y3node) * Y3_MAX_NODES);
    y3g.head = (u32*)y3_alloc((u64)tiles * 4);
    y3g.shead = (u32*)y3_alloc((u64)tiles * 4);
    y3g.spr = (y3sprite*)y3_alloc(sizeof(y3sprite) * Y3_MAX_SPRITES);
    y3g.jobs = (y3job*)y3_alloc(sizeof(y3job) * Y3_MAX_JOBS);
    y3g.shadow = (float*)y3_alloc((u64)Y3_SHADOW * Y3_SHADOW * 4);
    y3g.aa = 1;
    y3g.sky[0] = .1f; y3g.sky[1] = .2f; y3g.sky[2] = .4f;
    y3g.fog[0] = .5f; y3g.fog[1] = .6f; y3g.fog[2] = .7f;
    for (int i = 0; i < 3; ++i) { y3g.amb0[i] = .08f; y3g.amb1[i] = .16f; }
    yv_sysinfo si;
    int cpus = yv_sysinfo_get(&si) == 0 ? (int)si.cpus : 1;
    int want = cpus - 1 > Y3_MAX_WORKERS ? Y3_MAX_WORKERS : cpus - 1;
    y3g.tb = (y3tilebuf*)y3_alloc(sizeof(y3tilebuf) * (u64)(want + 1));
    for (int i = 0; i < want; ++i) {
        if (yv_thread(y3_worker, (void*)(long)(i + 1)) < 0) break;
        ++y3g.workers;
    }
}
// Небо сверху и у горизонта (он же цвет дымки), fog - на каком расстоянии дымка съедает половину.
static inline void y3_sky(u32 top, u32 horizon, float fog) {
    y3_rgb(top, 1, y3g.sky); y3_rgb(horizon, 1, y3g.fog);
    y3g.fogk = fog > 0 ? 1 / fog : 0;
}
// Рассеянный свет: снизу и сверху.
static inline void y3_ambient(u32 below, u32 above, float power) { y3_rgb(below, power, y3g.amb0); y3_rgb(above, power, y3g.amb1); }
// Солнце светит вдоль dir. Тени считаются в круге radius вокруг center.
static inline void y3_sun(y3v dir, u32 color, float power, y3v center, float radius) {
    y3g.sun = y3_mul(y3_norm(dir), -1);
    y3_rgb(color, power, y3g.sunc);
    y3g.sx = y3_norm(y3_cross(y3_abs(y3g.sun.y) > .95f ? y3_v(1, 0, 0) : y3_v(0, 1, 0), y3g.sun));
    y3g.sy = y3_cross(y3g.sun, y3g.sx);
    // Центр двигается целыми точками карты теней, иначе края теней дрожат на ходу.
    float t = 2 * radius / Y3_SHADOW, a = y3_dot(center, y3g.sx), b = y3_dot(center, y3g.sy);
    a = (float)y3_floor(a / t) * t; b = (float)y3_floor(b / t) * t;
    y3g.scen = y3_add(y3_add(y3_mul(y3g.sx, a), y3_mul(y3g.sy, b)), y3_mul(y3g.sun, y3_dot(center, y3g.sun)));
    y3g.srad = radius; y3g.sunOn = power > 0;
}

// ---- кадр ----
static void y3_begin(int w, int h, const y3cam* cam) {
    if (w > y3g.maxw) w = y3g.maxw;
    if (h > y3g.maxh) h = y3g.maxh;
    if (w < 16) w = 16;
    if (h < 16) h = 16;
    y3g.w = w; y3g.h = h; y3g.tw = (w + 63) / 64; y3g.th = (h + 63) / 64;
    y3g.cam = *cam;
    y3g.F = y3_cam_forward(cam);
    y3g.R = y3_v(y3_cos(cam->yaw), 0, -y3_sin(cam->yaw));
    y3g.U = y3_cross(y3g.F, y3g.R);
    float half = cam->fov * .5f;
    y3g.f = (float)h * .5f * y3_cos(half) / y3_sin(half);
    y3g.ox = (float)w * .5f; y3g.oy = (float)h * .5f;
    y3g.nitems = y3g.ntv = y3g.nlights = y3g.nspr = 0;
}
// Лампа: место, докуда достаёт, цвет и сила.
static inline int y3_lamp(y3v p, float reach, u32 color, float power) {
    if (y3g.nlights >= Y3_MAX_LIGHTS) return -1;
    y3light* l = &y3g.lights[y3g.nlights];
    l->p = p; l->r = reach; l->inv = 1 / (reach * reach); l->cone = -2; l->dir = y3_v(0, 0, 1);
    y3_rgb(color, power, l->col);
    return y3g.nlights++;
}
// Прожектор: светит вдоль dir конусом angle радиан от оси.
static inline int y3_spot(y3v p, y3v dir, float angle, float reach, u32 color, float power) {
    int i = y3_lamp(p, reach, color, power);
    if (i >= 0) { y3g.lights[i].dir = y3_norm(dir); y3g.lights[i].cone = y3_cos(angle); }
    return i;
}
static inline y3v y3_to_cam(y3v p) { y3v d = y3_sub(p, y3g.cam.pos); return y3_v(y3_dot(d, y3g.R), y3_dot(d, y3g.U), y3_dot(d, y3g.F)); }
#define Y3_NEAR 0.05f
static int y3_seen(y3v c, float r) {
    y3v p = y3_to_cam(c);
    if (p.z < Y3_NEAR - r) return 0;
    float ax = y3g.ox / y3g.f, ay = y3g.oy / y3g.f;
    return y3_abs(p.x) - ax * p.z < r * y3_sqrt(1 + ax * ax) && y3_abs(p.y) - ay * p.z < r * y3_sqrt(1 + ay * ay);
}
static void y3_draw(const y3mesh* mesh, y3m m, const y3mat* mat) {
    if (y3g.nitems >= Y3_MAX_ITEMS || y3g.ntv + mesh->nv > Y3_MAX_VERTS) return;
    float s = 0;
    for (int j = 0; j < 3; ++j) s = y3_max(s, m.m[j] * m.m[j] + m.m[4 + j] * m.m[4 + j] + m.m[8 + j] * m.m[8 + j]);
    float r = mesh->r * y3_sqrt(s);
    y3v c = y3_point(&m, mesh->c);
    int seen = y3_seen(c, r), casts = 0;
    if (y3g.sunOn && !(mat->flags & Y3_NOSHADOW)) {
        y3v d = y3_sub(c, y3g.scen);
        casts = y3_abs(y3_dot(d, y3g.sx)) < y3g.srad + r && y3_abs(y3_dot(d, y3g.sy)) < y3g.srad + r;
    }
    if (!seen && !casts) return;
    y3item* it = &y3g.items[y3g.nitems++];
    it->mesh = mesh; it->m = m; it->mat = *mat; it->base = y3g.ntv; it->seen = seen | casts << 1;
    it->nl = 0;
    y3g.ntv += mesh->nv;
}
// Мягкий кружок лицом к камере: снег, дым, искры, сияние лампы. add - прибавить свет.
static void y3_glow(y3v p, float r, u32 color, float alpha, int add) {
    if (y3g.nspr >= Y3_MAX_SPRITES) return;
    y3v c = y3_to_cam(p);
    if (c.z < .15f) return;
    float k = y3g.f / c.z;
    y3sprite s = { y3g.ox + c.x * k, y3g.oy - c.y * k, 1 / c.z, r * k, color, alpha, add };
    if (s.r < .6f) { s.alpha *= s.r / .6f; s.r = .6f; }
    if (s.x + s.r < 0 || s.y + s.r < 0 || s.x - s.r > (float)y3g.w || s.y - s.r > (float)y3g.h || s.r > 4000) return;
    y3g.spr[y3g.nspr++] = s;
}

// ---- геометрия ----
static void y3_job_verts(int j, int who) {
    (void)who;
    const y3job* jb = &y3g.jobs[j];
    const y3item* it = &y3g.items[jb->item];
    const float* m = it->m.m;
    // Нормаль при неравном масштабе: через векторные произведения столбцов.
    y3v c0 = y3_v(m[0], m[4], m[8]), c1 = y3_v(m[1], m[5], m[9]), c2 = y3_v(m[2], m[6], m[10]);
    y3v n0 = y3_cross(c1, c2), n1 = y3_cross(c2, c0), n2 = y3_cross(c0, c1);
    if (y3_dot(n0, c0) < 0) { n0 = y3_mul(n0, -1); n1 = y3_mul(n1, -1); n2 = y3_mul(n2, -1); }
    for (int i = jb->from; i < jb->to; ++i) {
        const y3vert* s = &it->mesh->v[i];
        y3tv* d = &y3g.tv[it->base + i];
        y3v p = y3_point(&it->m, s->p);
        y3v n = y3_norm(y3_add(y3_add(y3_mul(n0, s->n.x), y3_mul(n1, s->n.y)), y3_mul(n2, s->n.z)));
        y3v c = y3_to_cam(p);
        d->wx = p.x; d->wy = p.y; d->wz = p.z;
        d->nx = n.x; d->ny = n.y; d->nz = n.z;
        d->u = s->u * it->mat.uv; d->v = s->v * it->mat.uv;
        d->cx = c.x; d->cy = c.y; d->cz = c.z;
    }
}
// Плоскость величины по трём точкам экрана.
static inline void y3_plane(float* o, float a0, float a1, float a2, const float* x, const float* y, float inv) {
    float d1 = a1 - a0, d2 = a2 - a0;
    o[0] = (d1 * (y[2] - y[0]) - d2 * (y[1] - y[0])) * inv;
    o[1] = (d2 * (x[1] - x[0]) - d1 * (x[2] - x[0])) * inv;
    o[2] = a0 - o[0] * x[0] - o[1] * y[0];
}
static void y3_setup(const y3tv* a, const y3tv* b, const y3tv* c, int item, int two) {
    const y3tv* v[3] = { a, b, c };
    float x[3], y[3], w[3];
    for (int i = 0; i < 3; ++i) {
        w[i] = 1 / v[i]->cz;
        x[i] = y3g.ox + v[i]->cx * y3g.f * w[i];
        y[i] = y3g.oy - v[i]->cy * y3g.f * w[i];
    }
    float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
    int back = area < 0;
    if (area == 0 || (back && !two)) return;
    if (back) {
        const y3tv* t = v[1]; v[1] = v[2]; v[2] = t;
        float q = x[1]; x[1] = x[2]; x[2] = q;
        q = y[1]; y[1] = y[2]; y[2] = q;
        q = w[1]; w[1] = w[2]; w[2] = q;
        area = -area;
    }
    float x0 = y3_min(x[0], y3_min(x[1], x[2])), x1 = y3_max(x[0], y3_max(x[1], x[2]));
    float y0 = y3_min(y[0], y3_min(y[1], y[2])), y1 = y3_max(y[0], y3_max(y[1], y[2]));
    if (x1 < 0 || y1 < 0 || x0 >= (float)y3g.w || y0 >= (float)y3g.h) return;
    // Между центрами точек: такой треугольник ничего не закрасит.
    if (y3_floor(x0 - .5f) == y3_floor(x1 - .5f) || y3_floor(y0 - .5f) == y3_floor(y1 - .5f)) return;
    u32 id = __atomic_fetch_add(&y3g.ntris, 1, __ATOMIC_RELAXED) + 1;       // 0 - пусто, там небо
    if (id > Y3_MAX_TRIS) return;
    y3tri* t = &y3g.tris[id];
    t->item = item; t->back = back;
    t->x0 = x0; t->x1 = x1; t->y0 = y0; t->y1 = y1;
    for (int i = 0; i < 3; ++i) {
        int j = i == 2 ? 0 : i + 1;
        // Знак общего ребра у соседей меняется точно, до бита: щелей между ними нет.
        t->a[i] = y[i] - y[j]; t->b[i] = x[j] - x[i]; t->c[i] = x[i] * y[j] - x[j] * y[i];
    }
    float inv = 1 / area;
    y3_plane(t->w, w[0], w[1], w[2], x, y, inv);
    y3_plane(t->u, v[0]->u * w[0], v[1]->u * w[1], v[2]->u * w[2], x, y, inv);
    y3_plane(t->v, v[0]->v * w[0], v[1]->v * w[1], v[2]->v * w[2], x, y, inv);
    y3_plane(t->nx, v[0]->nx * w[0], v[1]->nx * w[1], v[2]->nx * w[2], x, y, inv);
    y3_plane(t->ny, v[0]->ny * w[0], v[1]->ny * w[1], v[2]->ny * w[2], x, y, inv);
    y3_plane(t->nz, v[0]->nz * w[0], v[1]->nz * w[1], v[2]->nz * w[2], x, y, inv);

    int tx0 = x0 > 0 ? (int)x0 >> 6 : 0, ty0 = y0 > 0 ? (int)y0 >> 6 : 0;
    int tx1 = x1 < (float)y3g.w ? (int)x1 >> 6 : y3g.tw - 1, ty1 = y1 < (float)y3g.h ? (int)y1 >> 6 : y3g.th - 1;
    for (int ty = ty0; ty <= ty1; ++ty)
        for (int tx = tx0; tx <= tx1; ++tx) {
            if (tx1 > tx0 && ty1 > ty0) {       // угол плитки, самый внутренний для ребра, снаружи - мимо
                int out = 0;
                for (int i = 0; i < 3 && !out; ++i) {
                    float px = (float)(t->a[i] > 0 ? tx * 64 + 64 : tx * 64), py = (float)(t->b[i] > 0 ? ty * 64 + 64 : ty * 64);
                    out = t->a[i] * px + t->b[i] * py + t->c[i] < 0;
                }
                if (out) continue;
            }
            u32 n = __atomic_fetch_add(&y3g.nnodes, 1, __ATOMIC_RELAXED) + 1;
            if (n >= Y3_MAX_NODES) return;
            y3g.nodes[n].tri = id;
            y3g.nodes[n].next = __atomic_exchange_n(&y3g.head[ty * y3g.tw + tx], n, __ATOMIC_ACQ_REL);
        }
}
// Расстояние до плоскостей отсечения: ближняя и четыре боковых с запасом в четыре экрана.
static inline float y3_side(const y3tv* v, int p) {
    float gx = 4 * y3g.ox / y3g.f, gy = 4 * y3g.oy / y3g.f;
    switch (p) {
    case 0: return v->cz - Y3_NEAR;
    case 1: return v->cx + gx * v->cz;
    case 2: return gx * v->cz - v->cx;
    case 3: return v->cy + gy * v->cz;
    default: return gy * v->cz - v->cy;
    }
}
static void y3_clip(const y3tv* a, const y3tv* b, const y3tv* c, int item, int two) {
    int need = 0;
    for (int p = 0; p < 5; ++p) {
        int o = (y3_side(a, p) < 0) + (y3_side(b, p) < 0) + (y3_side(c, p) < 0);
        if (o == 3) return;
        if (o) need |= 1 << p;
    }
    if (!need) { y3_setup(a, b, c, item, two); return; }
    y3tv poly[2][9];
    int n = 3, cur = 0;
    poly[0][0] = *a; poly[0][1] = *b; poly[0][2] = *c;
    for (int p = 0; p < 5; ++p) {
        if (!(need >> p & 1)) continue;
        int m = 0;
        for (int i = 0; i < n; ++i) {
            const y3tv *s = &poly[cur][i], *e = &poly[cur][i + 1 == n ? 0 : i + 1];
            float ds = y3_side(s, p), de = y3_side(e, p);
            if (ds >= 0) poly[!cur][m++] = *s;
            if ((ds >= 0) != (de >= 0)) {
                // Считаем всегда от внутренней точки: сосед получит ту же самую вершину.
                const y3tv *in = ds >= 0 ? s : e, *ou = ds >= 0 ? e : s;
                float di = ds >= 0 ? ds : de, dou = ds >= 0 ? de : ds, t = di / (di - dou);
                const float *q = (const float*)in, *r = (const float*)ou;
                float* d = (float*)&poly[!cur][m++];
                for (int k = 0; k < 11; ++k) d[k] = q[k] + (r[k] - q[k]) * t;
            }
        }
        cur = !cur; n = m;
        if (n < 3) return;
    }
    for (int i = 1; i + 1 < n; ++i) y3_setup(&poly[cur][0], &poly[cur][i], &poly[cur][i + 1], item, two);
}
static void y3_job_tris(int j, int who) {
    (void)who;
    const y3job* jb = &y3g.jobs[j];
    const y3item* it = &y3g.items[jb->item];
    const y3tv* v = y3g.tv + it->base;
    const u32* ix = it->mesh->i;
    int two = it->mat.flags & Y3_TWOSIDED;
    for (int i = jb->from; i < jb->to; i += 3) y3_clip(&v[ix[i]], &v[ix[i + 1]], &v[ix[i + 2]], jb->item, two);
}

// ---- тени ----
#define Y3_BANDS 32
static void y3_job_shadow(int band, int who) {
    (void)who;
    const int H = Y3_SHADOW / Y3_BANDS, by0 = band * H, by1 = by0 + H;
    float* sm = y3g.shadow;
    const y3f far4 = { 1e9f, 1e9f, 1e9f, 1e9f };
    for (int i = by0 * Y3_SHADOW; i < by1 * Y3_SHADOW; i += 4) *(y3f*)&sm[i] = far4;
    float k = Y3_SHADOW * .5f / y3g.srad, half = Y3_SHADOW * .5f;
    for (int q = 0; q < y3g.nitems; ++q) {
        const y3item* it = &y3g.items[q];
        if (!(it->seen & 2)) continue;
        float s = 0;
        const float* m = it->m.m;
        for (int j = 0; j < 3; ++j) s = y3_max(s, m[j] * m[j] + m[4 + j] * m[4 + j] + m[8 + j] * m[8 + j]);
        float r = it->mesh->r * y3_sqrt(s) * k + 1;
        float cy = half + y3_dot(y3_sub(y3_point(&it->m, it->mesh->c), y3g.scen), y3g.sy) * k;
        if (cy + r < (float)by0 || cy - r > (float)by1) continue;
        const y3tv* v = y3g.tv + it->base;
        const u32* ix = it->mesh->i;
        for (int i = 0; i < it->mesh->ni; i += 3) {
            float x[3], y[3], z[3];
            for (int j = 0; j < 3; ++j) {
                const y3tv* p = &v[ix[i + j]];
                y3v d = y3_sub(y3_v(p->wx, p->wy, p->wz), y3g.scen);
                x[j] = half + y3_dot(d, y3g.sx) * k; y[j] = half + y3_dot(d, y3g.sy) * k; z[j] = -y3_dot(d, y3g.sun);
            }
            float y0 = y3_min(y[0], y3_min(y[1], y[2])), y1 = y3_max(y[0], y3_max(y[1], y[2]));
            if (y1 < (float)by0 || y0 > (float)by1) continue;
            float x0 = y3_min(x[0], y3_min(x[1], x[2])), x1 = y3_max(x[0], y3_max(x[1], x[2]));
            if (x1 < 0 || x0 > Y3_SHADOW) continue;
            float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
            if (area == 0) continue;
            float inv = 1 / area, pz[3], ea[3], eb[3], ec[3], sg = area < 0 ? -1.f : 1.f;
            y3_plane(pz, z[0], z[1], z[2], x, y, inv);
            for (int j = 0; j < 3; ++j) {
                int n = j == 2 ? 0 : j + 1;
                ea[j] = (y[j] - y[n]) * sg; eb[j] = (x[n] - x[j]) * sg; ec[j] = (x[j] * y[n] - x[n] * y[j]) * sg;
            }
            int iy0 = y0 > (float)by0 ? (int)y0 : by0, iy1 = y1 < (float)(by1 - 1) ? (int)y1 : by1 - 1;
            int ix0 = x0 > 0 ? (int)x0 & ~3 : 0, ix1 = x1 < Y3_SHADOW - 1 ? (int)x1 : Y3_SHADOW - 1;
            for (int yy = iy0; yy <= iy1; ++yy) {
                float fy = (float)yy + .5f;
                float* row = sm + yy * Y3_SHADOW;
                for (int xx = ix0; xx <= ix1; xx += 4) {
                    y3f fx = { (float)xx + .5f, (float)xx + 1.5f, (float)xx + 2.5f, (float)xx + 3.5f };
                    y3i in = (ea[0] * fx + (eb[0] * fy + ec[0]) >= 0) & (ea[1] * fx + (eb[1] * fy + ec[1]) >= 0) & (ea[2] * fx + (eb[2] * fy + ec[2]) >= 0);
                    if (!__builtin_ia32_movmskps((y3f)in)) continue;
                    y3f d = pz[0] * fx + (pz[1] * fy + pz[2]), old = *(y3f*)&row[xx];
                    in &= d < old;
                    *(y3f*)&row[xx] = (y3f)((in & (y3i)d) | (~in & (y3i)old));
                }
            }
        }
    }
}

// ---- закраска ----
static inline y3f y3_f4(float v) { return (y3f){ v, v, v, v }; }
static inline y3f y3_sel(y3i m, y3f a, y3f b) { return (y3f)((m & (y3i)a) | (~m & (y3i)b)); }
static inline y3f y3_max4(y3f a, y3f b) { return __builtin_ia32_maxps(a, b); }
static inline y3f y3_min4(y3f a, y3f b) { return __builtin_ia32_minps(a, b); }
static inline y3f y3_sqrt4(y3f a) { return __builtin_elementwise_sqrt(a); }

static void y3_sample(const y3tex* t, y3f u, y3f v, float rho2, y3f* rgb) {
    union { float f; int i; } b; b.f = rho2 * (float)(1 << t->bits) * (float)(1 << t->bits) + 1e-20f;
    int lv = ((b.i >> 23) - 127 + 1) >> 1;          // половина двоичного логарифма, с округлением
    if (lv < 0) lv = 0;
    if (lv >= t->mips) lv = t->mips - 1;
    int bits = t->bits - lv, size = 1 << bits, mask = size - 1;
    const u32* px = t->lv[lv];
    for (int i = 0; i < 4; ++i) {
        float x = u[i] * (float)size - .5f, y = v[i] * (float)size - .5f;
        if (!(x > -1e8f && x < 1e8f && y > -1e8f && y < 1e8f)) x = y = 0;     // лишние точки в четвёрке
        int ix = y3_floor(x), iy = y3_floor(y);
        u32 fx = (u32)((x - (float)ix) * 256), fy = (u32)((y - (float)iy) * 256);
        u32 x0 = ix & mask, x1 = (ix + 1) & mask, y0 = (iy & mask) << bits, y1 = ((iy + 1) & mask) << bits;
        u32 p00 = px[y0 + x0], p10 = px[y0 + x1], p01 = px[y1 + x0], p11 = px[y1 + x1];
        u32 rb0 = (((p00 & 0xFF00FF) * (256 - fx) + (p10 & 0xFF00FF) * fx) >> 8) & 0xFF00FF;
        u32 rb1 = (((p01 & 0xFF00FF) * (256 - fx) + (p11 & 0xFF00FF) * fx) >> 8) & 0xFF00FF;
        u32 rb = (((rb0 * (256 - fy)) + rb1 * fy) >> 8) & 0xFF00FF;
        u32 g0 = ((p00 >> 8) & 255) * (256 - fx) + ((p10 >> 8) & 255) * fx;
        u32 g1 = ((p01 >> 8) & 255) * (256 - fx) + ((p11 >> 8) & 255) * fx;
        rgb[0][i] = (float)(rb >> 16); rgb[1][i] = (float)((g0 * (256 - fy) + g1 * fy) >> 16); rgb[2][i] = (float)(rb & 255);
    }
    const y3f k = y3_f4(1 / 255.f);
    for (int c = 0; c < 3; ++c) { y3f q = rgb[c] * k; rgb[c] = q * q; }
}
// Доля солнца в точке: четыре соседние точки карты теней со сглаживанием.
static y3f y3_shade(y3f x, y3f y, y3f z, y3f nx, y3f ny, y3f nz) {
    const float k = Y3_SHADOW * .5f / y3g.srad, off = 2.2f / k;      // отступ по нормали против ряби
    x += nx * off - y3g.scen.x; y += ny * off - y3g.scen.y; z += nz * off - y3g.scen.z;
    y3f sx = (x * y3g.sx.x + y * y3g.sx.y + z * y3g.sx.z) * k + (Y3_SHADOW * .5f - .5f);
    y3f sy = (x * y3g.sy.x + y * y3g.sy.y + z * y3g.sy.z) * k + (Y3_SHADOW * .5f - .5f);
    y3f d = -(x * y3g.sun.x + y * y3g.sun.y + z * y3g.sun.z) - .4f / k;
    y3f out;
    for (int i = 0; i < 4; ++i) {
        float fx = sx[i], fy = sy[i];
        if (!(fx > 0 && fy > 0 && fx < Y3_SHADOW - 2 && fy < Y3_SHADOW - 2)) { out[i] = 1; continue; }
        int ix = (int)fx, iy = (int)fy;
        fx -= (float)ix; fy -= (float)iy;
        const float* s = y3g.shadow + iy * Y3_SHADOW + ix;
        float a = s[0] > d[i], b = s[1] > d[i], c = s[Y3_SHADOW] > d[i], e = s[Y3_SHADOW + 1] > d[i];
        out[i] = y3_mix(y3_mix(a, b, fx), y3_mix(c, e, fx), fy);
    }
    return out;
}
static inline void y3_store(u32* dst, int n, y3f r, y3f g, y3f b) {
    y3f c[3] = { r, g, b };
    y3i o[3];
    for (int i = 0; i < 3; ++i) {      // плёночная кривая и гамма 2
        y3f x = c[i];
        x = (x * (2.51f * x + .03f)) / (x * (2.43f * x + .59f) + .14f);
        x = y3_sqrt4(y3_min4(y3_max4(x, y3_f4(0)), y3_f4(1))) * 255.f + .5f;
        o[i] = __builtin_ia32_cvttps2dq(x);
    }
    y3i p = o[0] << 16 | o[1] << 8 | o[2];
    if (n >= 4) __builtin_memcpy(dst, &p, 16);
    else for (int i = 0; i < n; ++i) dst[i] = (u32)p[i];
}
static void y3_run_tri(const y3tri* t, int x, int n, int y, u32* dst) {
    const y3item* it = &y3g.items[t->item];
    const y3mat* mt = &it->mat;
    float fy = (float)y + .5f, col[3];
    y3_rgb(mt->color, 1, col);
    const float side = t->back ? -1.f : 1.f, ry = -(fy - y3g.oy) / y3g.f, inf = 1 / y3g.f;
    const y3v F = y3g.F, R = y3g.R, U = y3g.U;
    for (int i = 0; i < n; i += 4) {
        y3f fx = { (float)(x + i) + .5f, (float)(x + i) + 1.5f, (float)(x + i) + 2.5f, (float)(x + i) + 3.5f };
        y3f iw = y3_max4(t->w[0] * fx + (t->w[1] * fy + t->w[2]), y3_f4(1e-7f)), w = 1.f / iw;
        y3f nx = t->nx[0] * fx + (t->nx[1] * fy + t->nx[2]);
        y3f ny = t->ny[0] * fx + (t->ny[1] * fy + t->ny[2]);
        y3f nz = t->nz[0] * fx + (t->nz[1] * fy + t->nz[2]);
        y3f nl = side / y3_sqrt4(nx * nx + ny * ny + nz * nz + 1e-20f);
        nx *= nl; ny *= nl; nz *= nl;
        y3f rx = (fx - y3g.ox) * inf;                       // луч из глаза, длина вдоль оси 1
        y3f dx = F.x + rx * R.x + ry * U.x, dy = F.y + rx * R.y + ry * U.y, dz = F.z + rx * R.z + ry * U.z;
        y3f px = y3g.cam.pos.x + dx * w, py = y3g.cam.pos.y + dy * w, pz = y3g.cam.pos.z + dz * w;
        y3f al[3] = { y3_f4(col[0]), y3_f4(col[1]), y3_f4(col[2]) };
        if (mt->tex) {
            y3f u = (t->u[0] * fx + (t->u[1] * fy + t->u[2])) * w, v = (t->v[0] * fx + (t->v[1] * fy + t->v[2])) * w, tc[3];
            // Как быстро бежит текстура по экрану: отсюда уровень уменьшенной копии.
            float ux = (t->u[0] - u[0] * t->w[0]) * w[0], uy = (t->u[1] - u[0] * t->w[1]) * w[0];
            float vx = (t->v[0] - v[0] * t->w[0]) * w[0], vy = (t->v[1] - v[0] * t->w[1]) * w[0];
            float r1 = ux * ux + vx * vx, r2 = uy * uy + vy * vy;
            y3_sample(mt->tex, u, v, .35f * y3_max(r1, r2) + .65f * y3_min(r1, r2), tc);
            for (int c = 0; c < 3; ++c) al[c] *= tc[c];
        }
        y3f h = ny * .5f + .5f, lit[3], hot[3] = { y3_f4(0), y3_f4(0), y3_f4(0) };
        for (int c = 0; c < 3; ++c) lit[c] = y3g.amb0[c] + (y3g.amb1[c] - y3g.amb0[c]) * h + mt->emit;
        y3f vl = 1.f / y3_sqrt4(dx * dx + dy * dy + dz * dz);      // к глазу
        y3f ex = -dx * vl, ey = -dy * vl, ez = -dz * vl;
        if (y3g.sunOn) {
            y3f nd = nx * y3g.sun.x + ny * y3g.sun.y + nz * y3g.sun.z;
            if (__builtin_ia32_movmskps((y3f)(nd > 0))) {
                nd = y3_max4(nd, y3_f4(0));
                y3f sh = y3_shade(px, py, pz, nx, ny, nz), k = nd * sh;
                for (int c = 0; c < 3; ++c) lit[c] += k * y3g.sunc[c];
                if (mt->gloss > 0) {
                    y3f hx = ex + y3g.sun.x, hy = ey + y3g.sun.y, hz = ez + y3g.sun.z;
                    y3f s = y3_max4((nx * hx + ny * hy + nz * hz) / y3_sqrt4(hx * hx + hy * hy + hz * hz + 1e-12f), y3_f4(0));
                    s *= s; s *= s; s *= s; s *= s; s *= s;
                    s *= k * mt->gloss * 1.6f;
                    for (int c = 0; c < 3; ++c) hot[c] += s * y3g.sunc[c];
                }
            }
        }
        for (int q = 0; q < it->nl; ++q) {
            const y3light* l = &y3g.lights[it->l[q]];
            y3f lx = l->p.x - px, ly = l->p.y - py, lz = l->p.z - pz;
            y3f d2 = lx * lx + ly * ly + lz * lz, k = y3_max4(1.f - d2 * l->inv, y3_f4(0));
            if (!__builtin_ia32_movmskps((y3f)(k > 0))) continue;
            y3f il = 1.f / y3_sqrt4(d2 + 1e-6f);
            lx *= il; ly *= il; lz *= il;
            y3f nd = y3_max4(nx * lx + ny * ly + nz * lz, y3_f4(0));
            k = k * k / (1.f + d2 * .15f);
            if (l->cone > -1) {
                y3f s = -(lx * l->dir.x + ly * l->dir.y + lz * l->dir.z);
                s = y3_min4(y3_max4((s - l->cone) * (1 / (1 - l->cone)), y3_f4(0)), y3_f4(1));
                k *= s * (2.f - s);
            }
            k *= nd;
            for (int c = 0; c < 3; ++c) lit[c] += k * l->col[c];
            if (mt->gloss > 0) {
                y3f hx = ex + lx, hy = ey + ly, hz = ez + lz;
                y3f s = y3_max4((nx * hx + ny * hy + nz * hz) / y3_sqrt4(hx * hx + hy * hy + hz * hz + 1e-12f), y3_f4(0));
                s *= s; s *= s; s *= s; s *= s; s *= s;
                s *= k * mt->gloss * 1.6f;
                for (int c = 0; c < 3; ++c) hot[c] += s * l->col[c];
            }
        }
        y3f o[3], ft = w * y3g.fogk, keep = 1.f / (1.f + ft * ft);
        for (int c = 0; c < 3; ++c) o[c] = (al[c] * lit[c] + hot[c]) * keep + y3g.fog[c] * (1.f - keep);
        y3_store(dst + i, n - i, o[0], o[1], o[2]);
    }
}
static void y3_run_sky(int x, int n, int y, u32* dst) {
    const y3v F = y3g.F, R = y3g.R, U = y3g.U;
    float ry = -((float)y + .5f - y3g.oy) / y3g.f, inf = 1 / y3g.f;
    for (int i = 0; i < n; i += 4) {
        y3f fx = { (float)(x + i) + .5f, (float)(x + i) + 1.5f, (float)(x + i) + 2.5f, (float)(x + i) + 3.5f };
        y3f rx = (fx - y3g.ox) * inf;
        y3f dx = F.x + rx * R.x + ry * U.x, dy = F.y + rx * R.y + ry * U.y, dz = F.z + rx * R.z + ry * U.z;
        y3f l = 1.f / y3_sqrt4(dx * dx + dy * dy + dz * dz);
        y3f t = y3_sqrt4(y3_max4(dy * l, y3_f4(0))), o[3];
        y3f s = y3_max4((dx * y3g.sun.x + dy * y3g.sun.y + dz * y3g.sun.z) * l, y3_f4(0));
        y3f g = s * s; g *= g; g *= g; y3f disc = g; disc *= disc; disc *= disc; disc *= disc; disc *= disc; disc *= disc; disc *= disc;
        disc *= disc; disc *= disc;
        for (int c = 0; c < 3; ++c) {
            o[c] = y3g.fog[c] + (y3g.sky[c] - y3g.fog[c]) * t;
            if (y3g.sunOn) o[c] += (g * .10f + disc * 3.f) * y3g.sunc[c];
        }
        y3_store(dst + i, n - i, o[0], o[1], o[2]);
    }
}
static void y3_tile_sprites(int tile, const y3tilebuf* b, int x0, int y0, int x1, int y1) {
    for (u32 n = y3g.shead[tile]; n; n = y3g.nodes[n].next) {
        const y3sprite* s = &y3g.spr[y3g.nodes[n].tri];
        int ax = (int)y3_max(s->x - s->r, (float)x0), bx = (int)y3_min(s->x + s->r + 1, (float)x1);
        int ay = (int)y3_max(s->y - s->r, (float)y0), by = (int)y3_min(s->y + s->r + 1, (float)y1);
        float ir = 1 / (s->r * s->r);
        int cr = (s->color >> 16) & 255, cg = (s->color >> 8) & 255, cb = s->color & 255;
        for (int y = ay; y < by; ++y)
            for (int x = ax; x < bx; ++x) {
                float dx = (float)x + .5f - s->x, dy = (float)y + .5f - s->y, k = 1 - (dx * dx + dy * dy) * ir;
                if (k <= 0 || b->z[(y - y0) * Y3_TILE + x - x0] > s->z) continue;
                int a = (int)(k * (s->add ? k : 1) * s->alpha * 256);
                if (a > 256) a = 256;
                u32* d = &y3g.px[y * y3g.w + x];
                int r = (*d >> 16) & 255, g = (*d >> 8) & 255, q = *d & 255;
                if (s->add) { r += cr * a >> 8; g += cg * a >> 8; q += cb * a >> 8; if (r > 255) r = 255; if (g > 255) g = 255; if (q > 255) q = 255; }
                else { r += (cr - r) * a >> 8; g += (cg - g) * a >> 8; q += (cb - q) * a >> 8; }
                *d = (u32)(r << 16 | g << 8 | q);
            }
    }
}
static void y3_job_tile(int tile, int who) {
    y3tilebuf* b = &y3g.tb[who];
    int x0 = tile % y3g.tw * Y3_TILE, y0 = tile / y3g.tw * Y3_TILE;
    int x1 = x0 + Y3_TILE < y3g.w ? x0 + Y3_TILE : y3g.w, y1 = y0 + Y3_TILE < y3g.h ? y0 + Y3_TILE : y3g.h;
    const y3f zero = { 0, 0, 0, 0 };
    for (int i = 0; i < Y3_TILE * Y3_TILE; i += 4) { *(y3f*)&b->z[i] = zero; *(y3f*)&b->id[i] = zero; }
    for (u32 n = y3g.head[tile]; n; n = y3g.nodes[n].next) {
        u32 id = y3g.nodes[n].tri;
        const y3tri* t = &y3g.tris[id];
        int ax = t->x0 > (float)x0 ? (int)t->x0 & ~3 : x0, bx = t->x1 < (float)(x1 - 1) ? (int)t->x1 : x1 - 1;
        int ay = t->y0 > (float)y0 ? (int)t->y0 : y0, by = t->y1 < (float)(y1 - 1) ? (int)t->y1 : y1 - 1;
        y3f lim[3];
        for (int i = 0; i < 3; ++i) lim[i] = y3_f4(t->a[i] > 0 || (t->a[i] == 0 && t->b[i] > 0) ? -1e-30f : 0);   // точка ровно на ребре достаётся одному
        const y3i num = { (int)id, (int)id, (int)id, (int)id };
        const y3f step = { .5f, 1.5f, 2.5f, 3.5f };
        for (int y = ay; y <= by; ++y) {
            float fy = (float)y + .5f, r0 = t->b[0] * fy + t->c[0], r1 = t->b[1] * fy + t->c[1], r2 = t->b[2] * fy + t->c[2], rw = t->w[1] * fy + t->w[2];
            float* zr = &b->z[(y - y0) * Y3_TILE];
            u32* ir = &b->id[(y - y0) * Y3_TILE];
            int in = 0;
            for (int x = ax; x <= bx; x += 4) {
                y3f fx = (float)x + step;
                y3i m = (t->a[0] * fx + r0 > lim[0]) & (t->a[1] * fx + r1 > lim[1]) & (t->a[2] * fx + r2 > lim[2]);
                if (!__builtin_ia32_movmskps((y3f)m)) { if (in) break; continue; }
                in = 1;
                y3f z = t->w[0] * fx + rw, old = *(y3f*)&zr[x - x0];
                m &= z > old;
                *(y3f*)&zr[x - x0] = y3_sel(m, z, old);
                *(y3i*)&ir[x - x0] = (m & num) | (~m & *(y3i*)&ir[x - x0]);
            }
        }
    }
    for (int y = y0; y < y1; ++y) {
        const u32* ir = &b->id[(y - y0) * Y3_TILE];
        u32* dst = &y3g.px[y * y3g.w + x0];
        int w = x1 - x0;
        for (int x = 0; x < w;) {
            int e = x + 1;
            while (e < w && ir[e] == ir[x]) ++e;
            if (ir[x]) y3_run_tri(&y3g.tris[ir[x]], x0 + x, e - x, y, dst + x);
            else y3_run_sky(x0 + x, e - x, y, dst + x);
            x = e;
        }
    }
    if (y3g.nspr) y3_tile_sprites(tile, b, x0, y0, x1, y1);
}

// Сглаживание лесенок по готовой картинке: где яркость прыгает, точка смешивается с
// соседями вдоль границы. Направление границы видно по четырём угловым соседям.
static inline int y3_luma(u32 c) { return (int)(((c >> 16) & 255) * 2 + ((c >> 8) & 255) * 5 + (c & 255)); }
static inline u32 y3_avg(u32 a, u32 b) { return (a & b) + (((a ^ b) & 0xFEFEFE) >> 1); }
static u32 y3_tap(float x, float y) {       // точка между пикселями, координаты от центра первого
    x = y3_clamp(x, 0, (float)(y3g.w - 2)); y = y3_clamp(y, 0, (float)(y3g.h - 2));
    int ix = (int)x, iy = (int)y;
    u32 fx = (u32)((x - (float)ix) * 256), fy = (u32)((y - (float)iy) * 256), o = 0;
    const u32* p = y3g.px + iy * y3g.w + ix;
    for (int s = 0; s < 24; s += 8) {
        u32 a = ((p[0] >> s) & 255) * (256 - fx) + ((p[1] >> s) & 255) * fx;
        u32 b = ((p[y3g.w] >> s) & 255) * (256 - fx) + ((p[y3g.w + 1] >> s) & 255) * fx;
        o |= ((a * (256 - fy) + b * fy) >> 16) << s;
    }
    return o;
}
static void y3_job_smooth(int band, int who) {
    (void)who;
    int w = y3g.w, h = y3g.h, y0 = band * 16, y1 = y0 + 16 < h ? y0 + 16 : h;
    for (int y = y0; y < y1; ++y) {
        const u32* s = y3g.px + y * w;
        u32* d = y3g.tmp + y * w;
        if (y == 0 || y == h - 1) { for (int x = 0; x < w; ++x) d[x] = s[x]; continue; }
        d[0] = s[0]; d[w - 1] = s[w - 1];
        int a = y3_luma(s[-w]), b = y3_luma(s[1 - w]), k = y3_luma(s[w]), l = y3_luma(s[w + 1]), m1 = y3_luma(s[1]);
        for (int x = 1; x < w - 1; ++x) {
            int c = y3_luma(s[x + 1 - w]), n = y3_luma(s[x + 1 + w]), m = m1;
            m1 = y3_luma(s[x + 1]);
            int lo = m, hi = m;             // a c / k n - углы
            if (a < lo) lo = a;
            if (c < lo) lo = c;
            if (k < lo) lo = k;
            if (n < lo) lo = n;
            if (a > hi) hi = a;
            if (c > hi) hi = c;
            if (k > hi) hi = k;
            if (n > hi) hi = n;
            d[x] = s[x];
            if (hi - lo > 64 && hi - lo > hi >> 3) {
                float dx = (float)((k + n) - (a + c)), dy = (float)((a + k) - (c + n));
                float q = 1 / (y3_min(y3_abs(dx), y3_abs(dy)) + y3_max((float)(a + c + k + n) / 32, 16));
                dx = y3_clamp(dx * q, -8, 8); dy = y3_clamp(dy * q, -8, 8);
                float fx = (float)x, fy = (float)y;
                u32 near2 = y3_avg(y3_tap(fx - dx / 6, fy - dy / 6), y3_tap(fx + dx / 6, fy + dy / 6));
                u32 far2 = y3_avg(near2, y3_avg(y3_tap(fx - dx / 2, fy - dy / 2), y3_tap(fx + dx / 2, fy + dy / 2)));
                int v = y3_luma(far2);
                d[x] = v < lo || v > hi ? near2 : far2;     // дальние соседи чужие: берём ближних
            }
            a = b; b = c; k = l; l = n;
        }
    }
}

static void y3_add_jobs(int item, int n, int step) {
    for (int i = 0; i < n && y3g.njobs < Y3_MAX_JOBS; i += step) {
        y3job* j = &y3g.jobs[y3g.njobs++];
        j->item = item; j->from = i; j->to = i + step < n ? i + step : n;
    }
}
// Каждому предмету достаются самые заметные на нём лампы.
static void y3_pick_lights(y3item* it) {
    float score[Y3_ITEM_LIGHTS];
    const float* m = it->m.m;
    // Расстояние до ящика вокруг предмета. По шару длинный пол или стена "доставали" до
    // всех ламп цеха сразу, нужным не хватало места, и на стыке плит был виден шов.
    y3v c = y3_point(&it->m, it->mesh->c), e = it->mesh->half;
    y3v b = y3_v(y3_abs(m[0]) * e.x + y3_abs(m[1]) * e.y + y3_abs(m[2]) * e.z,
                 y3_abs(m[4]) * e.x + y3_abs(m[5]) * e.y + y3_abs(m[6]) * e.z,
                 y3_abs(m[8]) * e.x + y3_abs(m[9]) * e.y + y3_abs(m[10]) * e.z);
    for (int i = 0; i < y3g.nlights; ++i) {
        const y3light* l = &y3g.lights[i];
        y3v q = y3_sub(l->p, c);
        float d = y3_len(y3_v(y3_max(y3_abs(q.x) - b.x, 0), y3_max(y3_abs(q.y) - b.y, 0), y3_max(y3_abs(q.z) - b.z, 0)));
        if (d >= l->r) continue;
        float k = (l->col[0] + l->col[1] + l->col[2]) * (1 - d / l->r) / (1 + d * d * .15f);
        int n = it->nl;
        if (n == Y3_ITEM_LIGHTS) { if (k <= score[n - 1]) continue; --n; }
        while (n > 0 && score[n - 1] < k) { score[n] = score[n - 1]; it->l[n] = it->l[n - 1]; --n; }
        score[n] = k; it->l[n] = (u8)i;
        if (it->nl < Y3_ITEM_LIGHTS) ++it->nl;
    }
}
// Посчитать кадр. Картинка в y3_pixels(), на экран она не попадает: см. y3_end.
static void y3_render(void) {
    int tiles = y3g.tw * y3g.th;
    for (int i = 0; i < tiles; ++i) y3g.head[i] = y3g.shead[i] = 0;
    y3g.ntris = 0; y3g.nnodes = 0;
    y3g.njobs = 0;
    for (int i = 0; i < y3g.nitems; ++i) { y3_pick_lights(&y3g.items[i]); y3_add_jobs(i, y3g.items[i].mesh->nv, 1024); }
    y3_par(y3_job_verts, y3g.njobs);
    if (y3g.sunOn) y3_par(y3_job_shadow, Y3_BANDS);
    y3g.njobs = 0;
    for (int i = 0; i < y3g.nitems; ++i) if (y3g.items[i].seen & 1) y3_add_jobs(i, y3g.items[i].mesh->ni, 768);
    y3_par(y3_job_tris, y3g.njobs);
    if (y3g.ntris > Y3_MAX_TRIS) y3g.ntris = Y3_MAX_TRIS;
    if (y3g.nnodes > Y3_MAX_NODES - 1) y3g.nnodes = Y3_MAX_NODES - 1;
    y3g.drawn = (int)y3g.ntris;
    for (int i = y3g.nspr - 1; i >= 0; --i) {         // с конца: в списке плитки порядок станет прямым
        const y3sprite* s = &y3g.spr[i];
        int x0 = (int)y3_max(s->x - s->r, 0) >> 6, y0 = (int)y3_max(s->y - s->r, 0) >> 6;
        int x1 = (int)y3_min(s->x + s->r, (float)(y3g.w - 1)) >> 6, y1 = (int)y3_min(s->y + s->r, (float)(y3g.h - 1)) >> 6;
        for (int ty = y0; ty <= y1; ++ty)
            for (int tx = x0; tx <= x1; ++tx) {
                if (y3g.nnodes + 1 >= Y3_MAX_NODES) break;
                y3node* n = &y3g.nodes[++y3g.nnodes];
                u32* h = &y3g.shead[ty * y3g.tw + tx];
                n->tri = (u32)i; n->next = *h; *h = y3g.nnodes;
            }
    }
    y3_par(y3_job_tile, tiles);
    if (y3g.aa) {
        y3_par(y3_job_smooth, (y3g.h + 15) / 16);
        u32* t = y3g.px; y3g.px = y3g.tmp; y3g.tmp = t;
    }
}
static inline u32* y3_pixels(void) { return y3g.px; }
// Посчитать кадр и положить в холст окна. Надписи поверх рисуются после, показывает yv_flush.
static void y3_end(void) {
    y3_render();
    yv_canvas(y3g.w, y3g.h);
    yv_blit(y3g.px, y3g.w, y3g.h, 0, 0);
}
#include "yv3dmesh.h"
#endif
