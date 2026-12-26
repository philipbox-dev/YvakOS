// ЫвакОС - кадр шестерни на заставке: покой совпадает с рисунком, поворот идёт
// в нужную сторону, таймер не рисует чаще положенного и молчит, пока заставка занята.
#include "../kernel/src/cpu/gearframe.hpp"
#include "../kernel/src/cpu/pit.hpp"
#include "../kernel/src/framebuffer.hpp"
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace yvak;

namespace yvak::pit {
static Hook g_hook = nullptr;
static u64 g_now = 0;
void setHook(Hook h) { g_hook = h; }
u64 ticks() { return g_now; }
}
namespace yvak::fb {
static int g_presents = 0;
void presentRect(u64, u64, u64, u64) { ++g_presents; }
}

namespace {
constexpr int SIZE = 64, CENTRE = 32, RADIUS = 30;
constexpr u32 PAPER = 0xFFF0E0D0u, GEAR = 0xFF204060u;

int g_failed = 0;
void check(bool ok, const char* what) {
    printf("%s: %s\n", ok ? "ok" : "ОШИБКА", what);
    if (!ok) ++g_failed;
}

struct Rig {
    std::vector<u32> gear, paper, out;
    gear::Scene scene;
    Rig() : gear(SIZE * SIZE, 0), paper(SIZE * SIZE, PAPER), out(SIZE * SIZE, 0) {
        scene.gear = gear.data(); scene.gearW = SIZE; scene.gearH = SIZE; scene.gearStride = SIZE;
        scene.centreX = CENTRE << 16; scene.centreY = CENTRE << 16; scene.radius = RADIUS;
        scene.under = paper.data(); scene.underStride = SIZE;
        scene.dst = out.data(); scene.dstStride = SIZE;
        scene.x0 = 0; scene.y0 = 0; scene.x1 = SIZE; scene.y1 = SIZE;
    }
    u32& px(std::vector<u32>& v, int x, int y) { return v[y * SIZE + x]; }
};

void restMatchesDrawing() {
    Rig r;
    // Рисунок без симметрии: полутона на краях ловят любое смещение на долю пикселя.
    for (int y = 2; y < 62; ++y)
        for (int x = 2; x < 62; ++x) {
            int dx = x - CENTRE, dy = y - CENTRE;
            if (dx * dx + dy * dy > RADIUS * RADIUS || (x + 3 * y) % 5) continue;
            u32 a = 40 + (u32)(x * 3) % 215;
            r.px(r.gear, x, y) = (a << 24) | (a / 2 << 16) | (a / 3 << 8) | (a / 4);
        }
    gear::draw(r.scene, 0);
    bool same = true;
    for (int y = 0; y < SIZE; ++y)
        for (int x = 0; x < SIZE; ++x) {
            u32 g = r.px(r.gear, x, y), p = PAPER, a = g >> 24;
            if (!a) { same = same && r.px(r.out, x, y) == p; continue; }
            u32 keep = 256 - (a + (a >> 7));
            u32 want = (g + ((((p & 0x00FF00FFu) * keep) >> 8) & 0x00FF00FFu) + ((((p & 0xFF00u) * keep) >> 8) & 0xFF00u)) | 0xFF000000u;
            same = same && r.px(r.out, x, y) == want;
        }
    check(same, "в покое кадр равен рисунку поверх бумаги");
    gear::draw(r.scene, gear::TURN);
    bool wrapped = true;
    std::vector<u32> again = r.out;
    gear::draw(r.scene, 0);
    for (int i = 0; i < SIZE * SIZE; ++i) wrapped = wrapped && again[i] == r.out[i];
    check(wrapped, "полный оборот возвращает ровно тот же кадр");
}

void turnsCounterclockwise() {
    Rig r;
    for (int y = 30; y < 35; ++y) for (int x = 50; x < 56; ++x) r.px(r.gear, x, y) = GEAR;
    gear::draw(r.scene, gear::TURN / 4);
    check(r.px(r.out, CENTRE, 12) == GEAR, "четверть оборота уносит правую метку наверх");
    check(r.px(r.out, 52, 32) == PAPER, "на старом месте метки осталась бумага");
}

void timerPacesAndHolds() {
    Rig r;
    fb::g_presents = 0;
    pit::g_now = 100;
    gear::start(r.scene, 0);
    for (u64 t = 101; t <= 260; ++t) { pit::g_now = t; pit::g_hook(t); }
    int frames = fb::g_presents;
    check(frames >= 8 && frames <= 10, "таймер рисует примерно раз в 16 мс");
    gear::hold(true);
    for (u64 t = 261; t <= 400; ++t) { pit::g_now = t; pit::g_hook(t); }
    check(fb::g_presents == frames, "пока заставка держит буфер, кадров нет");
    gear::hold(false);
    for (u64 t = 401; t <= 440; ++t) { pit::g_now = t; pit::g_hook(t); }
    check(fb::g_presents > frames, "после отпускания кадры идут снова");
    u32 turn = gear::stop();
    check(turn == 339 * gear::TURN_PER_MS, "угол считается по времени, а не по числу кадров");
    check(pit::g_hook == nullptr, "после остановки таймер снова свободен");
}
}

int main() {
    gear::init();
    restMatchesDrawing();
    turnsCounterclockwise();
    timerPacesAndHolds();
    if (g_failed) { printf("gear: провалено %d\n", g_failed); return 1; }
    printf("gear: OK\n");
    return 0;
}
