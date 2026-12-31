// ЫвакОС - проверка 3D-движка программ (userland/yv3d.h) на хосте: щели между
// треугольниками, глубина, отсечение, тени, потоки, фигуры, .obj и столкновения.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define YV_HOST
#include "../userland/yvakos.h"

static int g_cpus = 8, g_fails, g_checks;
typedef struct { void (*fn)(void*); void* arg; } Start;
static void* entry(void* p) { Start s = *(Start*)p; free(p); s.fn(s.arg); return 0; }
long yv_syscall(long n, long a, long b, long c, long d, long e) {
    (void)d; (void)e;
    switch (n) {
    case 34: memset((void*)a, 0, sizeof(yv_sysinfo)); ((yv_sysinfo*)a)->cpus = (u32)g_cpus; return 0;
    case 35: return (long)aligned_alloc(4096, ((u64)a + 4095) & ~4095ul);
    case 41: { Start* s = malloc(sizeof *s); s->fn = (void (*)(void*))a; s->arg = (void*)b; pthread_t t; return pthread_create(&t, 0, entry, s) ? -1 : 1; }
    case 42: if (__atomic_load_n((u32*)a, __ATOMIC_SEQ_CST) == (u32)b) usleep((unsigned)(c > 1 ? 200 : 50)); return 0;
    case 0: fprintf(stderr, "программа вышла\n"); exit(1);
    }
    return 0;
}
#include "../userland/yv3d.h"
#define CHECK(x) do { ++g_checks; if (!(x)) { ++g_fails; printf("  провал, строка %d: %s\n", __LINE__, #x); } } while (0)

static const int W = 400, H = 300;
static y3cam cam0(void) { y3cam c = { { 0, 0, 0 }, 0, 0, 1.0f }; return c; }
static u32 at(int x, int y) { return y3_pixels()[y * y3g.w + x]; }
static int near_(u32 a, u32 b, int d) { for (int s = 0; s < 24; s += 8) if (abs((int)(a >> s & 255) - (int)(b >> s & 255)) > d) return 0; return 1; }
static void flat(void) { y3g.sunOn = 0; y3g.aa = 0; y3_sky(0x000000, 0x000000, 0); y3_ambient(0xFFFFFF, 0xFFFFFF, 0); }
static u32 rnd_ = 1; static float rnd(void) { rnd_ ^= rnd_ << 13; rnd_ ^= rnd_ >> 17; rnd_ ^= rnd_ << 5; return (float)(rnd_ & 0xFFFFF) / 0xFFFFF; }

static void test_math(void) {
    float worst = 0;
    for (float a = -20; a < 20; a += .01f) worst = y3_max(worst, y3_abs(y3_sin(a) - (float)__builtin_sin(a)));
    CHECK(worst < 2e-4f);
    y3m m = y3_mm(y3_move(1, 2, 3), y3_roty(Y3_PI / 2));
    y3v p = y3_point(&m, y3_v(0, 0, 1));
    CHECK(y3_abs(p.x - 2) < 1e-3f && y3_abs(p.y - 2) < 1e-3f && y3_abs(p.z - 3) < 1e-3f);
    CHECK(y3_floor(-.5f) == -1 && y3_floor(2.9f) == 2 && y3_floor(-3) == -3);
}
// Стена из случайных треугольников без дыр: каждая точка закрашена, и ровно одним из них.
static void test_watertight(void) {
    flat();
    enum { N = 24 };
    y3v g[N + 1][N + 1];
    for (int j = 0; j <= N; ++j) for (int i = 0; i <= N; ++i) {
        float jx = i && i < N ? rnd() - .5f : 0, jy = j && j < N ? rnd() - .5f : 0;
        g[j][i] = y3_v(((float)i + jx * .45f) / N * 14 - 7, ((float)j + jy * .45f) / N * 14 - 7, 3 + rnd() * .5f);
    }
    y3mat mat = { 0xFFFFFF, 0, 1, 0, 1, 0 };
    static y3mesh one[N * N * 2];
    y3build b = y3_new((N + 1) * (N + 1), N * N * 2);
    for (int j = 0; j <= N; ++j) for (int i = 0; i <= N; ++i) y3_vert(&b, g[j][i], y3_v(0, 0, -1), 0, 0);
    for (int j = 0; j < N; ++j) for (int i = 0; i < N; ++i) {
        u32 k = (u32)(j * (N + 1) + i), d = k + N + 1;
        y3_tri(&b, k, d, d + 1); y3_tri(&b, k, d + 1, k + 1);
    }
    const y3mesh* m = y3_done(&b);
    for (int t = 0; t < 12; ++t) {
        y3cam c = cam0(); c.yaw = (rnd() - .5f) * .6f; c.pitch = (rnd() - .5f) * .6f;
        y3_begin(W, H, &c); y3_draw(m, y3_move(0, 0, 0), &mat); y3_render();
        int holes = 0;
        for (int i = 0; i < W * H; ++i) holes += !y3_pixels()[i];
        CHECK(holes == 0);
    }
    // Каждый треугольник отдельно: сумма закрашенных точек равна экрану, значит, дважды не красит.
    long sum = 0;
    for (int k = 0; k < N * N * 2; ++k) { one[k] = *m; one[k].i = m->i + k * 3; one[k].ni = 3; }
    y3cam c = cam0();
    for (int k = 0; k < N * N * 2; ++k) {
        y3_begin(W, H, &c); y3_draw(&one[k], y3_move(0, 0, 0), &mat); y3_render();
        for (int i = 0; i < W * H; ++i) sum += y3_pixels()[i] != 0;
    }
    if (sum != W * H) printf("    закрашено %ld из %d\n", sum, W * H);
    CHECK(sum == W * H);
}
static void test_depth(void) {
    flat();
    y3build b = y3_new(24, 12); y3_add_box(&b, 1, 1, 1, 1); const y3mesh* box = y3_done(&b);
    CHECK(box->nv == 24 && box->ni == 36);
    y3mat red = { 0xFF0000, 0, 1, 0, 1, 0 }, blue = { 0x0000FF, 0, 1, 0, 1, 0 };
    y3cam c = cam0();
    for (int order = 0; order < 2; ++order) {
        y3_begin(W, H, &c);
        if (order) y3_draw(box, y3_move(0, 0, 3), &red);
        y3_draw(box, y3_mm(y3_move(0, 0, 6), y3_scale(3, 3, 1)), &blue);
        if (!order) y3_draw(box, y3_move(0, 0, 3), &red);
        y3_render();
        CHECK((at(W / 2, H / 2) & 0xFF) < 40 && (at(W / 2, H / 2) >> 16) > 150);
        CHECK((at(W / 2 + 65, H / 2) & 0xFF) > 150 && (at(W / 2 + 65, H / 2) >> 16) < 40);
    }
    CHECK(y3g.drawn == 4);              // у каждого ящика видна одна грань
    // Внутри ящика: стены с изнанки не видны, а с Y3_TWOSIDED закрывают всё. Ближняя плоскость режет.
    y3_begin(W, H, &c); y3_draw(box, y3_move(0, 0, 0), &red); y3_render();
    CHECK(at(W / 2, H / 2) == 0);
    red.flags = Y3_TWOSIDED;
    for (float yaw = 0; yaw < 6.3f; yaw += .37f) {
        c.yaw = yaw; c.pitch = y3_sin(yaw * 3) * 1.4f;
        y3_begin(W, H, &c); y3_draw(box, y3_mm(y3_move(.1f, .1f, -.2f), y3_scale(1, 1, 50)), &red); y3_render();
        int holes = 0; for (int i = 0; i < W * H; ++i) holes += !y3_pixels()[i];
        CHECK(holes == 0);
    }
}
// Все фигуры вывернуты наружу: нормаль каждой грани смотрит туда же, куда нормали её углов.
static void outward(const y3mesh* m, int convex) {
    int bad = 0, in = 0;
    for (int i = 0; i < m->ni; i += 3) {
        const y3vert *a = &m->v[m->i[i]], *b = &m->v[m->i[i + 1]], *c = &m->v[m->i[i + 2]];
        y3v n = y3_cross(y3_sub(b->p, a->p), y3_sub(c->p, a->p));
        if (y3_len(n) < 1e-9f) continue;
        bad += y3_dot(n, y3_add(a->n, y3_add(b->n, c->n))) <= 0;
        in += convex && y3_dot(n, y3_sub(a->p, m->c)) <= 0;
    }
    CHECK(bad == 0); CHECK(in == 0); CHECK(m->ni > 0);
}
static void test_shapes(void) {
    y3build b = y3_new(24, 12); y3_add_box(&b, 1, 2, 3, 1); outward(y3_done(&b), 1);
    b = y3_new(400, 400); y3_add_cyl(&b, 1, .5f, 2, 24, 1); outward(y3_done(&b), 1);
    b = y3_new(400, 400); y3_add_cyl(&b, 1, 0, 2, 24, 1); outward(y3_done(&b), 1);
    b = y3_new(1000, 1000); y3_add_sphere(&b, 1, 24); outward(y3_done(&b), 1);
    b = y3_new(1000, 1000); y3_add_torus(&b, 2, .5f, 24, 12); outward(y3_done(&b), 0);
    b = y3_new(6000, 3000); y3_add_gear(&b, 24, 1, .2f, 5); const y3mesh* g = y3_done(&b);
    CHECK(g->nv < 6000 && g->ni < 9000 && g->nv > 1000);
    int bad = 0;
    for (int i = 0; i < 24 * 4 * 4 * 6; i += 3) {
        const y3vert *p = &g->v[g->i[i]];
        bad += y3_dot(y3_cross(y3_sub(g->v[g->i[i + 1]].p, p->p), y3_sub(g->v[g->i[i + 2]].p, p->p)), p->n) <= 0;
        // Наружные боковины зубьев и плоскости смотрят от середины шестерни, внутренний обод - к оси.
        if (y3_abs(p->n.y) > .9f) bad += p->n.y * p->p.y <= 0;
    }
    CHECK(bad == 0);
}
static void test_shadow(void) {
    y3g.aa = 0; y3_sky(0, 0, 0); y3_ambient(0xFFFFFF, 0xFFFFFF, .02f);
    y3build b = y3_new(4, 2);
    y3_quad(&b, y3_v(-10, 0, -10), y3_v(-10, 0, 10), y3_v(10, 0, 10), y3_v(10, 0, -10), 1, 1);
    const y3mesh* fl = y3_done(&b);
    b = y3_new(24, 12); y3_add_box(&b, 1, 1, 1, 1); const y3mesh* box = y3_done(&b);
    y3mat w = { 0xC0C0C0, 0, 1, 0, 0, 0 };
    y3cam c = { { 0, 9, 0 }, 0, -Y3_PI / 2 + .001f, .9f };
    y3_sun(y3_v(0, -1, .5f), 0xFFFFFF, 1, y3_v(0, 0, 0), 12);
    y3_begin(W, H, &c); y3_draw(fl, y3_move(0, 0, 0), &w); y3_draw(box, y3_move(0, 3, 0), &w); y3_render();
    // Ящик на высоте 3, солнце наклонено на 0.5: тень уезжает на 1.5 по z, это вверх на экране.
    float k = y3g.f / 9;
    CHECK((at(W / 2, H / 2 - (int)(1.5f * k)) & 255) < 60);
    CHECK((at(W / 2 + (int)(3 * k), H / 2) & 255) > 120);
    CHECK((at(W / 2, H / 2 + (int)(1.6f * k)) & 255) > 120);
    // На ровном освещённом полу нет ряби от собственной тени.
    y3_begin(W, H, &c); y3_draw(fl, y3_move(0, 0, 0), &w); y3_render();
    int lo = 255, hi = 0;
    for (int i = 0; i < W * H; ++i) { int v = (int)(y3_pixels()[i] & 255); if (v < lo) lo = v; if (v > hi) hi = v; }
    CHECK(hi - lo <= 2);
}
// Одна и та же сцена на одном ядре и на многих даёт одну и ту же картинку.
static void test_threads(void) {
    y3g.aa = 1;
    y3build b = y3_new(2000, 2000); y3_add_torus(&b, 1, .4f, 40, 20); const y3mesh* t = y3_done(&b);
    const y3tex* tx = y3_texture(Y3_BRICK, 7, 0xB05030, 0xB0A898, 3);
    y3mat m = { 0xFFFFFF, tx, 1, .5f, 0, 0 };
    static u32 first[400 * 300];
    int diff = 0;
    for (int r = 0; r < 60; ++r) {
        y3cam c = cam0(); c.pos.z = -4;
        y3_sky(0x4080C0, 0xC0D0E0, 60); y3_ambient(0x605040, 0x8090A0, .5f);
        y3_sun(y3_v(-1, -2, 1), 0xFFF0D0, 2, y3_v(0, 0, 0), 8);
        y3_begin(W, H, &c);
        y3_lamp(y3_v(1, 2, -2), 6, 0xFFB060, 3);
        rnd_ = 77;
        for (int i = 0; i < 40; ++i) { float x = rnd() * 6 - 3, y = rnd() * 4 - 2, z = rnd() * 5; y3_draw(t, y3_mm(y3_move(x, y, z), y3_rotx(rnd() * 6)), &m); }
        for (int i = 0; i < 100; ++i) { float x = rnd() * 6 - 3, y = rnd() * 4 - 2, z = rnd() * 5; y3_glow(y3_v(x, y, z), .05f, 0xFFFFFF, .7f, 0); }
        y3_render();
        if (!r) memcpy(first, y3_pixels(), sizeof first);
        else for (int i = 0; i < W * H; ++i) diff += first[i] != y3_pixels()[i];
    }
    CHECK(diff == 0);
}
// Пол из двух плит светится так же, как цельный: каждой плите достаются все лампы,
// которые до неё достают, и далёкие яркие их не вытесняют.
static void floor_shot(int split, u32* out) {
    y3cam c = { { 0, 9, 0 }, 0, -Y3_PI / 2 + .001f, .9f };
    y3mat w = { 0xC0C0C0, 0, 1, 0, 0, 0 };
    y3build b = y3_new(4, 2);
    float z0 = split ? 0 : -5;
    y3_quad(&b, y3_v(-10, 0, z0), y3_v(-10, 0, 5), y3_v(10, 0, 5), y3_v(10, 0, z0), 1, 1);
    const y3mesh* fl = y3_done(&b);
    y3_begin(W, H, &c);
    for (int i = 0; i < 12; ++i) y3_lamp(y3_v(-9 + 1.6f * (float)i, 2, -40), 8, 0xFFFFFF, 50);
    for (int i = 0; i < 6; ++i) y3_lamp(y3_v(-9 + 3.6f * (float)i, 2, 1.5f), 4, 0xFFFFFF, 2);
    y3_draw(fl, y3_move(0, 0, 0), &w);
    if (split) y3_draw(fl, y3_move(0, 0, -5), &w);
    y3_render();
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) out[y * W + x] = at(x, y);
}
static void test_lights(void) {
    static u32 whole[W * H], two[W * H];
    flat();
    floor_shot(0, whole); floor_shot(1, two);
    int bad = 0;
    for (int i = 0; i < W * H; ++i) bad += !near_(whole[i], two[i], 3);
    CHECK(bad == 0);
    if (bad) printf("    разных точек %d из %d\n", bad, W * H);
    CHECK((whole[H / 2 * W + W / 2] & 255) > 40);
}
static void test_obj(void) {
    const char* cube = "# куб\nmtllib a.mtl\nv -1 -1 1\nv 1 -1 1\nv 1 1 1\nv -1 1 1\r\nv -1 -1 -1e0\nv 1 -1 -1.0\nv 1 1 -1\nv -1 1 -10e-1\n"
        "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\nf 1/1 2/2 3/3 4/4\nf 6 5 8 7\nf 5//  1 4 8\nf 2 6 7 3\nf 4 3 7 8\nf -4 -3 -7 -8\nf 1 2 99\nf 1 2\n";
    const y3mesh* m = y3_obj(cube);
    CHECK(m && m->ni == 36 && m->nv == 36);
    if (m) { outward(m, 1); CHECK(y3_abs(m->r - 1.7320508f) < 1e-3f); }
    CHECK(!y3_obj("") && !y3_obj("v 1 2 3\n") && !y3_obj("f 1 2 3"));
}
static void test_walk(void) {
    y3box b[3] = { y3_box(2, 0, -5, 2.05f, 3, 5), y3_box(-3, 0, -1, -2, .3f, 1), y3_box(-6, 0, -1, -5, 1.2f, 1) };
    y3v p = y3_v(0, 0, 0);
    y3_walk(b, 3, &p, y3_v(50, 0, .5f), .3f, 1.7f, .4f);
    CHECK(p.x < 1.71f && p.x > 1 && p.z > .49f);               // тонкую стену не пробить, вдоль скользит
    p = y3_v(0, 0, 0); y3_walk(b, 3, &p, y3_v(-2.5f, 0, 0), .3f, 1.7f, .4f);
    CHECK(y3_abs(p.y - .3f) < 1e-4f && p.x < -2.4f);           // на ступеньку зашёл
    int on = y3_walk(b, 3, &p, y3_v(0, -.1f, 0), .3f, 1.7f, .4f);
    CHECK(on && y3_abs(p.y - .3f) < 1e-3f);
    p = y3_v(-4, 0, 0); y3_walk(b, 3, &p, y3_v(-1, 0, 0), .3f, 1.7f, .4f); CHECK(p.x > -4.71f && p.y == 0);
    y3v n; int w = -1;
    float t = y3_ray(b, 3, y3_v(0, 1, 0), y3_v(1, 0, 0), 100, &n, &w);
    CHECK(y3_abs(t - 2) < 1e-4f && w == 0 && n.x == -1);
    CHECK(y3_ray(b, 3, y3_v(0, 5, 0), y3_v(1, 0, 0), 100, &n, &w) < 0);
}
static void test_limits(void) {       // переполнить всё сразу и не упасть
    flat(); y3g.aa = 1;
    y3build b = y3_new(9000, 17000); y3_add_sphere(&b, 1, 128); const y3mesh* s = y3_done(&b);
    y3mat m = { 0xFFFFFF, 0, 1, 1, 0, 0 };
    y3cam c = cam0();
    y3_sun(y3_v(0, -1, 0), 0xFFFFFF, 1, y3_v(0, 0, 0), 10);
    y3_begin(99999, -5, &c); CHECK(y3g.w == y3g.maxw && y3g.h == 16);
    y3_begin(W, H, &c);
    for (int i = 0; i < 5000; ++i) { y3_draw(s, y3_move(0, 0, 2 + (float)i * .01f), &m); y3_lamp(y3_v(0, 0, 0), 5, 0xFFFFFF, 1); y3_glow(y3_v(0, 0, 1), 2, 0xFFFFFF, 1, 1); }
    y3_render(); y3_render();
    CHECK(y3g.drawn <= Y3_MAX_TRIS);
    y3_begin(W, H, &c); y3_draw(s, y3_scale(0, 0, 0), &m); y3_draw(s, y3_mm(y3_move(0, 0, 1), y3_scale(1, 0, 1)), &m); y3_render();
}
int main(void) {
    y3_init(W, H);
    CHECK(y3g.workers == 7);
    test_math(); test_watertight(); test_depth(); test_shapes(); test_shadow(); test_threads(); test_lights(); test_obj(); test_walk(); test_limits();
    printf("yv3d: %d проверок, провалов %d\n", g_checks, g_fails);
    fflush(stdout);
    _exit(g_fails != 0);
}
