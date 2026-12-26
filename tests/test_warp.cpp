// ЫвакОС - деформация окна для анимаций: лампа, приближение, растяжение.
#include <cassert>
#include <cstdio>
#include <vector>
#include "ui/warp.hpp"

using namespace yvak::ui;

struct Table {
    std::vector<WarpRow> rows = std::vector<WarpRow>(4096);
    Warp w;
    Table() { w.rows = rows.data(); w.cap = (int)rows.size(); }
};

static const Rect WIN(100, 100, 400, 300);
static const Rect ICON(200, 1040, 40, 40);

static void startOfAnimationIsTheWindowItself() {
    Table t;
    warpLamp(t.w, WIN, ICON, 0);
    assert(t.w.bounds == WIN);
    for (int i = 0; i < t.w.count; ++i) {
        assert(t.w.rows[i].src == i);
        assert(t.w.rows[i].x0 == WIN.x && t.w.rows[i].x1 == WIN.right());
    }
}

static void endOfLampIsTheIcon() {
    Table t;
    warpLamp(t.w, WIN, ICON, 256);
    assert(t.w.bounds.y >= ICON.y - 1 && t.w.bounds.bottom() <= ICON.bottom() + 1);
    assert(t.w.bounds.x >= ICON.x && t.w.bounds.right() <= ICON.right());
}

// Середина лампы: низ уже узкий, верх ещё широкий, и строки идут по порядку.
static void lampNarrowsNearIconFirst() {
    Table t;
    warpLamp(t.w, WIN, ICON, 100);
    int firstW = -1, lastW = -1, prevSrc = -1;
    for (int i = 0; i < t.w.count; ++i) {
        const WarpRow& r = t.w.rows[i];
        if (r.src < 0) continue;
        assert(r.src >= prevSrc);
        prevSrc = r.src;
        if (firstW < 0) firstW = r.x1 - r.x0;
        lastW = r.x1 - r.x0;
    }
    assert(firstW > lastW);
}

static void lampWorksWithPanelOnTop() {
    Table t;
    Rect topIcon(200, 0, 40, 40);
    warpLamp(t.w, WIN, topIcon, 256);
    assert(t.w.bounds.bottom() <= topIcon.bottom() + 1);
}

static void zoomGrowsFromTheMiddle() {
    Table t;
    Rect small = warpShrunk(WIN, 200);
    warpBetween(t.w, WIN, small, WIN, 0);
    assert(t.w.bounds == small);
    warpBetween(t.w, WIN, small, WIN, 256);
    assert(t.w.bounds == WIN);
}

static void stretchCoversEveryScreenRow() {
    Table t;
    Rect full(0, 0, 1920, 1040);
    warpBetween(t.w, WIN, WIN, full, 128);
    for (int i = 0; i < t.w.count; ++i) assert(t.w.rows[i].src >= 0 && t.w.rows[i].src < WIN.h);
}

static void tableNeverOverflows() {
    std::vector<WarpRow> rows(10);
    Warp w;
    w.rows = rows.data();
    w.cap = 10;
    warpBetween(w, WIN, WIN, Rect(0, 0, 1920, 1040), 256);
    assert(w.count == 10);
}

int main() {
    startOfAnimationIsTheWindowItself();
    endOfLampIsTheIcon();
    lampNarrowsNearIconFirst();
    lampWorksWithPanelOnTop();
    zoomGrowsFromTheMiddle();
    stretchCoversEveryScreenRow();
    tableNeverOverflows();
    std::puts("warp: ok");
}
