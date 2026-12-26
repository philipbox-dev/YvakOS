// ЫвакОС - кадр вращающейся шестерни (см. gearframe.hpp).
#include "gearframe.hpp"
#include "pit.hpp"
#include "../framebuffer.hpp"

namespace yvak::gear {
namespace {
constexpr int STEPS = 4096;
constexpr u64 FRAME_MS = 16;
// cos и sin шага таблицы (2 пи / 4096) в формате 2.30.
constexpr i64 STEP_COS = 1073740561, STEP_SIN = 1647099;

int g_sin[STEPS];
bool g_tableReady = false;

Scene g_scene;
volatile bool g_running = false;
volatile int g_held = 0;
u32 g_base = 0;
u64 g_started = 0, g_lastFrame = 0;

inline u32 lerp(u32 a, u32 b, u32 t) {
    u32 rb = (((a & 0x00FF00FFu) * (256 - t) + (b & 0x00FF00FFu) * t) >> 8) & 0x00FF00FFu;
    u32 ag = ((((a >> 8) & 0x00FF00FFu) * (256 - t) + ((b >> 8) & 0x00FF00FFu) * t)) & 0xFF00FF00u;
    return rb | ag;
}

inline u32 over(u32 top, u32 under) {
    u32 a = top >> 24;
    if (!a) return under;
    u32 keep = 256 - (a + (a >> 7));
    u32 rb = (((under & 0x00FF00FFu) * keep) >> 8) & 0x00FF00FFu;
    u32 g = (((under & 0x0000FF00u) * keep) >> 8) & 0x0000FF00u;
    return (top + rb + g) | 0xFF000000u;
}

inline u32 sample(const Scene& s, i64 u, i64 v) {
    int ix = (int)(u >> 16), iy = (int)(v >> 16);
    if (u < 0 || v < 0 || ix >= s.gearW - 1 || iy >= s.gearH - 1) return 0;
    const u32* a = s.gear + (i64)iy * s.gearStride + ix;
    const u32* b = a + s.gearStride;
    u32 fx = (u32)(u >> 8) & 255, fy = (u32)(v >> 8) & 255;
    if (!fx && !fy) return a[0];
    return lerp(lerp(a[0], a[1], fx), lerp(b[0], b[1], fx), fy);
}

u32 turnAt(u64 now) { return g_base + (u32)((now - g_started) * TURN_PER_MS); }

void onTick(u64 now) {
    if (!g_running || g_held) return;
    if (!g_started) { g_started = now; g_lastFrame = now; return; }
    if (now - g_lastFrame < FRAME_MS) return;
    g_lastFrame = now;
    draw(g_scene, turnAt(now));
    fb::presentRect((u64)g_scene.x0, (u64)g_scene.y0, (u64)(g_scene.x1 - g_scene.x0), (u64)(g_scene.y1 - g_scene.y0));
}
}

void init() {
    if (g_tableReady) return;
    // Плавающей точки здесь нет, поэтому таблицу катаем поворотом в целых числах.
    // Строим четверть, остальное зеркалим: так sin(0) ровно 0, cos(0) ровно 1,
    // и шестерня в покое совпадает с рисунком пиксель в пиксель.
    i64 s = 0, c = (i64)1 << 30;
    for (int i = 0; i <= STEPS / 4; ++i) {
        int v = (int)((s + ((i64)1 << 13)) >> 14);
        g_sin[i] = v;
        g_sin[STEPS / 2 - i] = v;
        g_sin[(STEPS / 2 + i) % STEPS] = -v;
        g_sin[(STEPS - i) % STEPS] = -v;
        i64 ns = (s * STEP_COS + c * STEP_SIN) >> 30;
        c = (c * STEP_COS - s * STEP_SIN) >> 30;
        s = ns;
    }
    g_tableReady = true;
}

int sinStep(int step) { return g_sin[step & (STEPS - 1)]; }

void draw(const Scene& s, u32 turn) {
    int a = (int)((turn >> 4) & (STEPS - 1));
    i64 sn = g_sin[a], cs = g_sin[(a + STEPS / 4) & (STEPS - 1)];
    int ax = s.originX + (s.centreX >> 16), ay = s.originY + (s.centreY >> 16);
    int r2 = (s.radius + 1) * (s.radius + 1);
    for (int y = s.y0; y < s.y1; ++y) {
        u32* out = s.dst + (i64)y * s.dstStride;
        const u32* paper = s.under + (i64)y * s.underStride;
        i64 dy = ((i64)(y - s.originY) << 16) - s.centreY;
        for (int x = s.x0; x < s.x1; ++x) {
            int ox = x - ax, oy = y - ay;
            if (ox * ox + oy * oy > r2) { out[x] = paper[x]; continue; }
            i64 dx = ((i64)(x - s.originX) << 16) - s.centreX;
            // Обратный ход: для точки экрана ищем, откуда она приехала при повороте
            // против часовой. Округления нет: при нулевом угле адрес целый.
            i64 u = ((cs * dx - sn * dy) >> 16) + s.centreX;
            i64 v = ((sn * dx + cs * dy) >> 16) + s.centreY;
            out[x] = over(sample(s, u, v), paper[x]);
        }
    }
}

void start(const Scene& scene, u32 turn) {
    g_running = false;
    g_scene = scene;
    g_base = turn;
    g_started = 0;
    pit::setHook(onTick);
    g_running = true;
}

u32 stop() {
    g_running = false;
    u32 turn = g_started ? turnAt(pit::ticks()) : g_base;
    pit::setHook(nullptr);
    return turn;
}

void hold(bool on) { g_held = g_held + (on ? 1 : -1); }

void nudge(u32 delta) {
    if (g_started) return;
    g_base += delta;
    draw(g_scene, g_base);
    fb::presentRect((u64)g_scene.x0, (u64)g_scene.y0, (u64)(g_scene.x1 - g_scene.x0), (u64)(g_scene.y1 - g_scene.y0));
}
}
