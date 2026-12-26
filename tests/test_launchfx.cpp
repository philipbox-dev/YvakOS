// ЫвакОС - отклик запуска (ui/launchfx.hpp): прыжок, мигание, таблица запусков.
#include <cassert>
#include <cstdio>
#include <cstring>
#include "ui/launchfx.hpp"

using namespace yvak;
using namespace yvak::ui;

static void bounceStartsOnGroundAndPeaksInTheMiddle() {
    assert(launchfx::bounce(0) == 0);
    assert(launchfx::bounce(launchfx::BOUNCE_MS) == 0);
    assert(launchfx::bounce(launchfx::BOUNCE_MS / 2) == launchfx::BOUNCE_H);
    for (u64 t = 0; t < 5000; t += 7) {
        int h = launchfx::bounce(t);
        assert(h >= 0 && h <= launchfx::BOUNCE_H);
    }
}

static void caretShowsRightAfterInputThenBlinks() {
    assert(launchfx::caretVisible(0));
    assert(launchfx::caretVisible(launchfx::BLINK_MS - 1));
    assert(!launchfx::caretVisible(launchfx::BLINK_MS));
    assert(launchfx::caretVisible(2 * launchfx::BLINK_MS));
}

static void windowTakesItsAppOnce() {
    launchfx::Table t;
    u32 a = t.add(5, "app-browser", 100), b = t.add(-1, nullptr, 100);
    assert(a != b && a && b);
    launchfx::Pending e;
    assert(t.take(b, e) && e.app == -1 && e.icon[0] == 0 && t.n == 1);
    assert(t.take(a, e) && e.app == 5 && std::strcmp(e.icon, "app-browser") == 0 && t.n == 0);
    assert(!t.take(a, e));
    assert(!t.take(0, e));
}

static void pruneDropsDeadAndExpired() {
    launchfx::Table t;
    u32 dead = t.add(1, "", 0), slow = t.add(2, "", 0), fresh = t.add(3, "", 20000);
    t.prune(launchfx::TIMEOUT_MS, [&](u32 tag) { return tag != dead; });
    assert(t.n == 1 && t.find(fresh) == 0 && t.find(slow) < 0);
}

static void fullTableEvictsOldest() {
    launchfx::Table t;
    u32 first = t.add(0, "", 0);
    for (int i = 1; i < launchfx::MAX_PENDING; ++i) t.add(i, "", 0);
    u32 extra = t.add(99, "", 0);
    assert(t.n == launchfx::MAX_PENDING && t.find(first) < 0 && t.find(extra) >= 0);
}

int main() {
    bounceStartsOnGroundAndPeaksInTheMiddle();
    caretShowsRightAfterInputThenBlinks();
    windowTakesItsAppOnce();
    pruneDropsDeadAndExpired();
    fullTableEvictsOldest();
    std::puts("test_launchfx: ok");
}
