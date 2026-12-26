// ЫвакОС - эффекты закрытия окна (ui/closefx.hpp): осколки покрывают окно целиком, в
// начале эффекта окно на месте, к концу от него ничего не остаётся, рисунок не вылезает
// за свои границы и за clip.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "ui/closefx.hpp"

using namespace yvak;
using namespace yvak::ui;
using namespace yvak::ui::closefx;

constexpr int W = 320, H = 200, SW = 960, SH = 720, OX = 300, OY = 200;
constexpr u32 BG = 0xFF102030u;

struct Scene {
    std::vector<u32> src = std::vector<u32>(W * H), dst = std::vector<u32>(SW * SH, BG);
    Scene() { for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) src[y * W + x] = 0xFF000000u | (u32)(x * 0x10101 % 0xFFFFFF) | (u32)y; }
    Target target(Rect clip = Rect(0, 0, SW, SH)) {
        Target t;
        t.dst = dst.data(); t.dstStride = SW; t.clip = clip;
        t.ox = OX; t.oy = OY; t.k = 1;
        t.src = src.data(); t.srcStride = W; t.srcW = W; t.srcH = H; t.srcK = 1;
        return t;
    }
    int changed() const { int n = 0; for (u32 v : dst) n += v != BG; return n; }
};

static State* make(int kind, float ix = 300, float iy = 10) {
    auto* s = new State;
    setup(*s, kind, W, H, 0, ix, iy, 7);
    return s;
}

static bool insideShard(const Shard& sh, float x, float y) {
    auto side = [](float ax, float ay, float bx, float by, float px, float py) { return (bx - ax) * (py - ay) - (by - ay) * (px - ax); };
    float a = side(sh.ax, sh.ay, sh.bx, sh.by, x, y), b = side(sh.bx, sh.by, sh.cx, sh.cy, x, y), c = side(sh.cx, sh.cy, sh.ax, sh.ay, x, y);
    return (a >= 0 && b >= 0 && c >= 0) || (a <= 0 && b <= 0 && c <= 0);
}

static void shardsCoverTheWindow() {
    for (int kind : { FX_GLASS, FX_BOOM }) {
        State* s = make(kind);
        assert(s->shards > 20 && s->shards <= MAX_SHARDS);
        for (int y = 1; y < H; y += 7)
            for (int x = 1; x < W; x += 7) {
                bool hit = false;
                for (int i = 0; i < s->shards && !hit; ++i) hit = insideShard(s->shard[i], x + 0.5f, y + 0.5f);
                assert(hit);
            }
        delete s;
    }
}

// В самом начале окно стоит, где стояло: точки вдали от трещин совпадают с окном.
static void startLooksLikeTheWindow() {
    for (int kind : { FX_GLASS, FX_WATER, FX_PAPER }) {
        State* s = make(kind, 0, 0);
        Scene sc;
        render(*s, 0.0f, sc.target());
        int same = 0;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) same += sc.dst[(OY + y) * SW + OX + x] == sc.src[y * W + x];
        assert(same > W * H * 7 / 10);
        delete s;
    }
}

static void endLeavesNothing() {
    for (int kind : { FX_GLASS, FX_WATER, FX_PAPER, FX_BOOM }) {
        State* s = make(kind);
        Scene sc;
        render(*s, durationMs(kind) / 1000.0f, sc.target());
        assert(sc.changed() == 0);
        delete s;
    }
}

static void staysInsideBoundsAndClip() {
    for (int kind : { FX_GLASS, FX_WATER, FX_PAPER, FX_BOOM })
        for (float ts : { 0.05f, 0.3f, 0.6f, 0.9f }) {
            State* s = make(kind);
            Rect b = bounds(*s, ts).offset(OX, OY);
            Scene sc;
            render(*s, ts, sc.target());
            if (ts < 0.7f) assert(sc.changed() > 0);
            for (int y = 0; y < SH; ++y)
                for (int x = 0; x < SW; ++x)
                    if (sc.dst[y * SW + x] != BG && !b.contains(x, y)) { std::fprintf(stderr, "kind %d ts %.2f at %d,%d bounds %d,%d %dx%d\n", kind, ts, x, y, b.x, b.y, b.w, b.h); std::abort(); }
            Scene part;
            Rect clip(OX + 40, OY + 30, 100, 60);
            render(*s, ts, part.target(clip));
            for (int y = 0; y < SH; ++y)
                for (int x = 0; x < SW; ++x)
                    if (part.dst[y * SW + x] != BG) assert(clip.contains(x, y));
            delete s;
        }
}

// Сборка кадра режет экран на полосы: эффект по кускам должен совпасть с целым.
static void stripsMatchWhole() {
    for (int kind : { FX_GLASS, FX_WATER, FX_PAPER, FX_BOOM }) {
        State* s = make(kind);
        Scene whole, strips;
        render(*s, 0.4f, whole.target());
        for (int y = 0; y < SH; y += 97) render(*s, 0.4f, strips.target(Rect(0, y, SW, imin(97, SH - y))));
        assert(whole.dst == strips.dst);
        delete s;
    }
}

static void sineIsClose() {
    for (float x = -20; x < 20; x += 0.01f) {
        double ref = __builtin_sin((double)x);
        assert(__builtin_fabs(detail::fsin(x) - ref) < 0.002);
    }
}

int main() {
    sineIsClose();
    shardsCoverTheWindow();
    startLooksLikeTheWindow();
    endLeavesNothing();
    staysInsideBoundsAndClip();
    stripsMatchWhole();
    std::puts("test_closefx: ok");
}
