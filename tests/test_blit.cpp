// ЫвакОС - области и смешивание на SSE2: быстрый путь обязан рисовать то же, что медленный.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "ui/blit.hpp"
#include "ui/region.hpp"

using namespace yvak;
using namespace yvak::ui;

static u32 premulRandom() {
    u32 a = rand() % 5 == 0 ? 0 : rand() % 3 == 0 ? 255 : rand() & 255;
    u32 r = (rand() & 255) * a / 255, g = (rand() & 255) * a / 255, b = (rand() & 255) * a / 255;
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static void blendRowMatchesScalar() {
    for (int round = 0; round < 2000; ++round) {
        int n = rand() % 40;
        std::vector<u32> src(n + 1), a(n + 1), b(n + 1);
        for (int i = 0; i < n; ++i) { src[i] = premulRandom(); a[i] = b[i] = (u32)rand() ^ ((u32)rand() << 16); }
        auto c = a;
        blit::compositeRow(c.data(), src.data(), n);
        for (int i = 0; i < n; ++i) assert(c[i] == over(b[i], src[i]));
        assert(c[n] == a[n]);
        blit::blendRow(a.data(), src.data(), n);
        for (int i = 0; i < n; ++i) if (src[i]) b[i] = over(b[i] | blit::OPAQUE, src[i]) | blit::OPAQUE;
        for (int i = 0; i < n; ++i) assert(a[i] == b[i]);
    }
}

static void blendOnMaterialMatchesScalar() {
    for (int round = 0; round < 2000; ++round) {
        int n = rand() % 40;
        std::vector<u32> src(n + 1), under(n + 1), a(n + 1), b(n + 1);
        for (int i = 0; i < n; ++i) { src[i] = premulRandom(); under[i] = (u32)rand() ^ ((u32)rand() << 16); a[i] = b[i] = 0x12345678; }
        blit::blendRowOn(a.data(), src.data(), under.data(), n);
        for (int i = 0; i < n; ++i) if (src[i]) b[i] = over(under[i] | blit::OPAQUE, src[i]) | blit::OPAQUE;
        for (int i = 0; i < n; ++i) assert(a[i] == b[i]);
    }
}

static void solidMatchesScalar() {
    for (int round = 0; round < 500; ++round) {
        u32 c = premulRandom();
        std::vector<u32> a(17), b(17);
        for (int i = 0; i < 17; ++i) a[i] = b[i] = (u32)rand() ^ ((u32)rand() << 16);
        blit::blendSolid(a.data(), c, 17);
        if (c) for (int i = 0; i < 17; ++i) b[i] = over(b[i] | blit::OPAQUE, c) | blit::OPAQUE;
        for (int i = 0; i < 17; ++i) assert(a[i] == b[i]);
    }
}

static void streamCopiesEverything() {
    std::vector<u32> src(64), dst(70);
    for (int i = 0; i < 64; ++i) src[i] = (u32)i * 77;
    for (int off = 0; off < 5; ++off) {
        blit::streamRow(dst.data() + off, src.data(), 64);
        for (int i = 0; i < 64; ++i) assert(dst[off + i] == src[i]);
    }
}

static void halveIsCloseToBoxAverage() {
    std::vector<u32> a(48), b(48), out(30);
    for (int i = 0; i < 48; ++i) { a[i] = rand() & 0xFFFFFF; b[i] = rand() & 0xFFFFFF; }
    for (int off = 0; off < 4; ++off) {
        blit::halveRow(out.data() + off, a.data(), b.data(), 24);
        for (int i = 0; i < 24; ++i) {
            for (int shift = 0; shift < 24; shift += 8) {
                int sum = 0;
                for (u32 p : { a[i * 2], a[i * 2 + 1], b[i * 2], b[i * 2 + 1] }) sum += (p >> shift) & 255;
                int got = (out[off + i] >> shift) & 255;
                assert(abs(got - sum / 4) <= 2);
            }
        }
    }
}

static long area(const Region<16>& r) {
    long s = 0;
    for (int i = 0; i < r.count; ++i) s += (long)r.rects[i].w * r.rects[i].h;
    return s;
}

static void subtractCutsHole() {
    Region<16> r;
    r.set(Rect(0, 0, 100, 100));
    assert(r.subtract(Rect(25, 25, 50, 50)));
    assert(r.count == 4 && area(r) == 10000 - 2500);
    for (int i = 0; i < r.count; ++i) assert(!r.rects[i].intersects(Rect(25, 25, 50, 50)));
}

static void subtractCoveringEmpties() {
    Region<16> r;
    r.set(Rect(10, 10, 20, 20));
    assert(r.subtract(Rect(0, 0, 100, 100)) && r.count == 0);
}

static void subtractOutsideKeeps() {
    Region<16> r;
    r.set(Rect(0, 0, 10, 10));
    assert(r.subtract(Rect(50, 50, 5, 5)) && r.count == 1 && area(r) == 100);
}

// Не влезло: область не меняется, значит, ничего не потеряется на экране.
static void overflowLeavesRegionIntact() {
    Region<2> small;
    small.set(Rect(0, 0, 100, 100));
    assert(!small.subtract(Rect(25, 25, 50, 50)));
    assert(small.count == 1 && small.rects[0] == Rect(0, 0, 100, 100));
}

static void intersectIntoClips() {
    Region<16> r, out;
    r.set(Rect(0, 0, 100, 100));
    r.subtract(Rect(0, 0, 50, 100));
    r.intersectInto(out, Rect(40, 40, 20, 20));
    assert(out.count == 1 && out.rects[0] == Rect(50, 40, 10, 20));
}

int main() {
    for (int w : {1, 21, 256, 3840}) for (int scaled : {1, 8, 77, 1280, 1920}) {
        std::vector<u32> src(w), dst(scaled, 0x7f102030);
        for (auto& pixel : src) pixel = premulRandom();
        i64 step = ((i64)w<<16)/scaled;
        int skip = scaled/5;
        blit::nearestRow(dst.data()+skip, src.data(), scaled-skip, skip*step, step);
        for (int i=0; i<scaled; ++i)
            assert(dst[i] == (i<skip ? 0x7f102030u : over(0x7f102030,src[(step*i)>>16])));
    }
    blendRowMatchesScalar(); blendOnMaterialMatchesScalar(); solidMatchesScalar();
    streamCopiesEverything(); halveIsCloseToBoxAverage();
    subtractCutsHole(); subtractCoveringEmpties(); subtractOutsideKeeps();
    overflowLeavesRegionIntact(); intersectIntoClips();
    puts("тест смешивания и областей пройден");
}
