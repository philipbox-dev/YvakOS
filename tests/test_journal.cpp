// ЫвакОС - постоянный журнал: окно кольца, имена файлов, уборка старых загрузок.
#include <cassert>
#include <cstdio>
#include <string>
#include "fs/journal_names.hpp"

using namespace yvak::journal;

static void ringFromStartWhenNothingLost() {
    RingSpan r = ringSince(100, 100, 0, 4096);
    assert(r.offset == 0 && r.count == 100 && r.lost == 0);
}

static void ringContinuesFromCursor() {
    RingSpan r = ringSince(250, 250, 200, 4096);
    assert(r.offset == 200 && r.count == 50 && r.lost == 0);
}

static void ringAfterTrimReportsLoss() {
    // Кольцо держит байты 1000..1500, а записано было только до 900.
    RingSpan r = ringSince(1500, 500, 900, 4096);
    assert(r.lost == 100 && r.offset == 0 && r.count == 500);
}

static void ringRespectsCap() {
    RingSpan r = ringSince(1500, 500, 1100, 64);
    assert(r.offset == 100 && r.count == 64 && r.lost == 0);
}

static void ringNothingNew() {
    RingSpan r = ringSince(1500, 500, 1500, 64);
    assert(r.count == 0 && r.lost == 0);
    r = ringSince(1500, 500, 1700, 64);
    assert(r.count == 0);
}

static void namesSortByBoot() {
    char a[64], b[64];
    makeName(a, sizeof a, 42, 2026, 11, 30, 12, 51, 1);
    assert(std::string(a) == "0042_2026-11-30_12-51_001.log");
    makeName(b, sizeof b, 42, 2026, 11, 30, 12, 51, 12);
    assert(std::string(a) < std::string(b));
    makeName(b, sizeof b, 43, 2000, 1, 1, 0, 0, 1);
    assert(std::string(a) < std::string(b));
    assert(bootNumber(a) == 42);
    char tiny[8];
    makeName(tiny, sizeof tiny, 1, 2026, 1, 1, 1, 1, 1);
    assert(std::string(tiny) == "0001_20");
}

static void parsesBootNumber() {
    assert(bootNumber("0042_2026-11-30_12-51.log") == 42);
    assert(bootNumber("12345_x.log") == 12345);
    assert(bootNumber("journal.log") == -1);
    assert(bootNumber("0042_2026.txt") == -1);
    assert(bootNumber("_1.log") == -1);
    assert(bootNumber("1234567_x.log") == -1);
}

static void prunesOnlyOldBoots() {
    assert(shouldPrune(1, 1 + KEEP_BOOTS));
    assert(!shouldPrune(2, 1 + KEEP_BOOTS));
    assert(!shouldPrune(-1, 100));
}

static void cutsAfterLastNewline() {
    const char* t = "aaaa\nbbbb\ncc";
    assert(cutAt(t, 12) == 10);
    assert(cutAt("xxxxxxxx", 8) == 8);
    assert(cutAt("a\nxxxxxx", 8) == 8);   // перевод строки в первой половине не годится
}

int main() {
    cutsAfterLastNewline();
    ringFromStartWhenNothingLost();
    ringContinuesFromCursor();
    ringAfterTrimReportsLoss();
    ringRespectsCap();
    ringNothingNew();
    namesSortByBoot();
    parsesBootNumber();
    prunesOnlyOldBoots();
    std::puts("journal: OK");
}
