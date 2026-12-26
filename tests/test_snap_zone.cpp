// ЫвакОС - прилипание окна к краям, когда мониторов несколько.
#include <cassert>
#include <cstdio>
#include "ui/snapzone.hpp"

using namespace yvak::ui;

// MateView слева 0..1920, BenQ справа 1920..4480.
static const SnapArea LEFT_SCREEN{ 0, 0, 1920, true, false, true };
static const SnapArea RIGHT_SCREEN{ 1920, 0, 4480, false, true, true };

static void outerEdgesSnap() {
    assert(snapZone(LEFT_SCREEN, 0, 500) == SNAP_LEFT);
    assert(snapZone(RIGHT_SCREEN, 4479, 500) == SNAP_RIGHT);
    assert(snapZone(LEFT_SCREEN, 900, 0) == SNAP_TOP);
    assert(snapZone(RIGHT_SCREEN, 3000, 1) == SNAP_TOP);
}

// Иначе окно нельзя перетащить на соседний монитор: оно прилипнет на границе.
static void edgeBetweenMonitorsDoesNotSnap() {
    assert(snapZone(LEFT_SCREEN, 1919, 500) == SNAP_NONE);
    assert(snapZone(RIGHT_SCREEN, 1920, 500) == SNAP_NONE);
}

static void middleOfScreenDoesNotSnap() {
    assert(snapZone(LEFT_SCREEN, 900, 500) == SNAP_NONE);
    assert(snapZone(RIGHT_SCREEN, 3000, 700) == SNAP_NONE);
}

static void monitorAboveDisablesTop() {
    SnapArea lower{ 0, 1080, 1920, true, true, false };
    assert(snapZone(lower, 900, 1080) == SNAP_NONE);
}

static void cornersGiveQuarters() {
    SnapArea a{ 0, 0, 1920, true, true, true, 1040 };
    assert(snapZone(a, 0, 20) == SNAP_TOP_LEFT);
    assert(snapZone(a, 1919, 20) == SNAP_TOP_RIGHT);
    assert(snapZone(a, 0, 1039) == SNAP_BOTTOM_LEFT);
    assert(snapZone(a, 1919, 1000) == SNAP_BOTTOM_RIGHT);
    assert(snapZone(a, 0, 500) == SNAP_LEFT);
    assert(snapZone(a, 900, 0) == SNAP_TOP);
}

int main() {
    outerEdgesSnap(); edgeBetweenMonitorsDoesNotSnap(); cornersGiveQuarters();
    middleOfScreenDoesNotSnap(); monitorAboveDisablesTop();
    puts("тест прилипания окон пройден");
}
