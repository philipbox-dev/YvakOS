// ЫвакОС - магниты окон и арифметика дня рождения.
#include <cassert>
#include <cstdio>
#include "ui/magnet.hpp"
#include "desk/birthday.hpp"

using namespace yvak::ui;
using namespace yvak::desk;

static const Rect SCREEN(0, 0, 1920, 1040);

static void sticksToScreenEdges() {
    Rect r = magnetMove(Rect(8, 7, 400, 300), SCREEN, nullptr, 0);
    assert(r.x == 0 && r.y == 0);
    r = magnetMove(Rect(1515, 735, 400, 300), SCREEN, nullptr, 0);
    assert(r.right() == 1920 && r.bottom() == 1040);
}

static void farFromEdgesStaysPut() {
    Rect r = magnetMove(Rect(300, 200, 400, 300), SCREEN, nullptr, 0);
    assert(r.x == 300 && r.y == 200);
}

// Третье окно встаёт в паз между двумя нестандартными.
static void fitsBetweenNeighbours() {
    Rect others[] = { Rect(0, 0, 700, 1040) };
    Rect r = magnetMove(Rect(706, 300, 500, 300), SCREEN, others, 1);
    assert(r.x == 700);
    Rect beside = magnetMove(Rect(1200, 300, 400, 300), SCREEN, others, 1);
    assert(beside.x == 1200);
}

static void neighbourAtOtherHeightIsIgnored() {
    Rect others[] = { Rect(500, 0, 300, 100) };
    Rect r = magnetMove(Rect(806, 400, 300, 200), SCREEN, others, 1);
    assert(r.x == 806);
}

static void resizeEdgeSnaps() {
    Rect others[] = { Rect(900, 0, 300, 1040) };
    Rect r(100, 100, 400, 400);
    assert(magnetEdgeX(893, r, SCREEN, others, 1) == 900);
    assert(magnetEdgeY(1033, r, SCREEN, others, 1) == 1040);
    assert(magnetEdgeX(600, r, SCREEN, others, 1) == 600);
}

static void parsesDates() {
    Birthday b;
    assert(parseBirthday("25.12", b) && b.day == 25 && b.month == 12 && b.year == 0);
    assert(parseBirthday("29.02.2000", b) && b.year == 2000);
    assert(!parseBirthday("31.02", b));
    assert(!parseBirthday("12", b));
    assert(!parseBirthday("1.13", b));
    assert(!parseBirthday("1.1.20", b));
    assert(!parseBirthday("аб", b));
    assert(!parseBirthday("", b));
}

static void countsDays() {
    Birthday b{ 10, 11, 0 };
    assert(daysUntilBirthday(b, 2026, 11, 7) == 3);
    assert(daysUntilBirthday(b, 2026, 11, 10) == 0);
    assert(daysUntilBirthday(b, 2026, 11, 11) == 364);
}

static void leapDayInOrdinaryYear() {
    Birthday b{ 29, 2, 2000 };
    assert(daysUntilBirthday(b, 2026, 2, 28) == 0);
    assert(daysUntilBirthday(b, 2028, 2, 28) == 1);
}

static void jubileeOnlyWithYear() {
    assert(isJubilee(Birthday{ 1, 1, 2000 }, 2030));
    assert(!isJubilee(Birthday{ 1, 1, 2000 }, 2031));
    assert(!isJubilee(Birthday{ 1, 1, 0 }, 2030));
    assert(!isJubilee(Birthday{ 1, 1, 2030 }, 2030));
}

int main() {
    sticksToScreenEdges(); farFromEdgesStaysPut(); fitsBetweenNeighbours();
    neighbourAtOtherHeightIsIgnored(); resizeEdgeSnaps();
    parsesDates(); countsDays(); leapDayInOrdinaryYear(); jubileeOnlyWithYear();
    puts("тест магнитов и дня рождения пройден");
}
