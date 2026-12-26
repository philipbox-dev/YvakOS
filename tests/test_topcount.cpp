// ЫвакОС - счёт ключей для сторожа стола (lib/topcount.hpp).
#include <cassert>
#include <cstdio>
#include "lib/topcount.hpp"

using namespace yvak;

static void topIsSortedByCount() {
    topcount::Counter<8> c;
    for (int i = 0; i < 5; ++i) c.add(0xA);
    for (int i = 0; i < 9; ++i) c.add(0xB);
    c.add(0xC, 3);
    topcount::Entry out[3];
    int n = c.top(out, 3);
    assert(n == 3);
    assert(out[0].key == 0xB && out[0].count == 9);
    assert(out[1].key == 0xA && out[1].count == 5);
    assert(out[2].key == 0xC && out[2].count == 3);
}

static void askingMoreThanPresentGivesWhatExists() {
    topcount::Counter<4> c;
    c.add(1);
    topcount::Entry out[4];
    assert(c.top(out, 4) == 1 && out[0].key == 1);
    topcount::Counter<4> empty;
    assert(empty.top(out, 4) == 0);
}

static void overflowIsCountedNotLost() {
    topcount::Counter<2> c;
    c.add(1); c.add(2); c.add(3); c.add(3);
    assert(c.n == 2 && c.dropped == 2);
}

int main() {
    topIsSortedByCount();
    askingMoreThanPresentGivesWhatExists();
    overflowIsCountedNotLost();
    std::puts("test_topcount: ok");
}
