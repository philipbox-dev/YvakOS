// ЫвакОС - подбор масштаба по размеру монитора.
#include <cassert>
#include <cstdio>
#include "desk/dpi.hpp"

using yvak::desk::autoScalePercent;

static void mateViewGets175() { assert(autoScalePercent(3840, 2560, 610, 0) == 175); }
static void desktop1440Stays100() { assert(autoScalePercent(2560, 1440, 597, 0) == 100); }
static void manualDiagonalWins() { assert(autoScalePercent(3840, 2160, 10, 270) == 175); }
static void unknownSizeFallsBack() {
    assert(autoScalePercent(3840, 2160, 0, 0) == 200);
    assert(autoScalePercent(1920, 1080, 0, 0) == 100);
}
static void clampsToRange() {
    assert(autoScalePercent(1024, 768, 2000, 0) == 100);
    assert(autoScalePercent(3840, 2160, 100, 0) == 300);
}

int main() {
    mateViewGets175(); desktop1440Stays100(); manualDiagonalWins(); unknownSizeFallsBack(); clampsToRange();
    puts("тест подбора масштаба пройден");
}
