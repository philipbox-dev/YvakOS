// ЫвакОС - список повреждений и часы кадра.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "ui/damage.hpp"
#include "ui/frameclock.hpp"

using namespace yvak;
using namespace yvak::ui;

static bool covered(const DamageList<32>& d, int x, int y) {
    for (int i = 0; i < d.count; ++i) if (d.rects[i].contains(x, y)) return true;
    return false;
}

static void farApartStaySeparate() {
    DamageList<32> d;
    d.add(Rect(0, 0, 40, 40));
    d.add(Rect(1000, 700, 40, 40));
    assert(d.count == 2 && d.area() == 3200);
}

static void touchingGrowsWithoutWaste() {
    DamageList<32> d;
    d.add(Rect(0, 0, 40, 40));
    d.add(Rect(40, 0, 40, 40));
    assert(d.count == 1 && d.area() == 3200);
}

static void insideIsDropped() {
    DamageList<32> d;
    d.add(Rect(0, 0, 100, 100));
    d.add(Rect(10, 10, 5, 5));
    assert(d.count == 1 && d.area() == 10000);
}

// Раньше касание углом склеивало оба в большой квадрат с пустотой внутри.
static void cornerOverlapDoesNotPaintEmptiness() {
    DamageList<32> d;
    d.add(Rect(0, 0, 100, 100));
    d.add(Rect(90, 90, 100, 100));
    assert(d.area() == 10000 + 10000 - 100);
    assert(!covered(d, 150, 20));
}

static void rectsNeverOverlap() {
    for (int round = 0; round < 3000; ++round) {
        DamageList<32> d;
        std::vector<Rect> all;
        for (int i = 0; i < 60; ++i) {
            Rect r(rand() % 500, rand() % 500, 1 + rand() % 120, 1 + rand() % 120);
            all.push_back(r);
            d.add(r);
        }
        assert(d.count <= 32);
        for (int i = 0; i < d.count; ++i)
            for (int j = i + 1; j < d.count; ++j) assert(!d.rects[i].intersects(d.rects[j]));
        for (const Rect& r : all)
            for (int k = 0; k < 8; ++k) assert(covered(d, r.x + rand() % r.w, r.y + rand() % r.h));
    }
}

static void clockSnapsToFrames() {
    FrameClock c;
    c.setRefresh(144000);
    assert(c.periodUs == 6944);
    assert(c.frameStart(10000) == 6944);
    assert(c.nextFrame(10000) == 13888);
    assert(c.sameFrame(7000, 13000) && !c.sameFrame(6000, 7000));
}

static void clockFollowsRealVblank() {
    FrameClock c;
    c.setRefresh(60000);
    c.anchor(5000);
    assert(c.frameStart(5000) == 5000);
    assert(c.frameStart(5000 + 16666 + 1) == 5000 + 16666);
    assert(c.frameStart(1000) == 5000);
}

static void silentMonitorMeansSixty() {
    FrameClock c;
    c.setRefresh(0);
    assert(c.periodUs == 16666);
}

int main() {
    farApartStaySeparate(); touchingGrowsWithoutWaste(); insideIsDropped();
    cornerOverlapDoesNotPaintEmptiness(); rectsNeverOverlap();
    clockSnapsToFrames(); clockFollowsRealVblank(); silentMonitorMeansSixty();
    puts("тест повреждений и часов кадра пройден");
}
