// Границы приёма TCP: дыры, склейка, порядок для SACK, переход через ноль.
#include <cassert>
#include <cstdint>
#include <cstdio>
namespace yvak { using u32 = uint32_t; using i32 = int32_t; }
using yvak::u32;
#define TCP_RANGES_HOST
#include "../kernel/src/net/tcp_ranges.hpp"
using namespace yvak::net;

static void mergesNeighbours() {
    SeqRange r[SEQ_RANGES]; int n = 0;
    rangeAdd(r, n, 100, 200);
    rangeAdd(r, n, 300, 400);
    assert(n == 2 && r[0].seq == 300);
    rangeAdd(r, n, 200, 300);
    assert(n == 1 && r[0].seq == 100 && r[0].end == 400);
}

static void freshBlockGoesFirst() {
    SeqRange r[SEQ_RANGES]; int n = 0;
    rangeAdd(r, n, 100, 200);
    rangeAdd(r, n, 300, 400);
    rangeAdd(r, n, 150, 160);
    assert(n == 2 && r[0].seq == 100 && r[0].end == 200 && r[1].seq == 300);
}

static void forgetsOldestWhenFull() {
    SeqRange r[SEQ_RANGES]; int n = 0;
    for (u32 i = 0; i < SEQ_RANGES + 1; ++i) rangeAdd(r, n, 100 + i * 100, 150 + i * 100);
    assert(n == SEQ_RANGES && r[0].seq == 100 + SEQ_RANGES * 100 && r[SEQ_RANGES - 1].seq == 200);
}

static void drainStopsAtHole() {
    SeqRange r[SEQ_RANGES]; int n = 0;
    rangeAdd(r, n, 100, 200);
    rangeAdd(r, n, 300, 400);
    assert(rangeDrain(r, n, 50) == 50 && n == 2);
    assert(rangeDrain(r, n, 100) == 200 && n == 1);
    assert(rangeDrain(r, n, 350) == 400 && n == 0);
}

static void survivesWrap() {
    SeqRange r[SEQ_RANGES]; int n = 0;
    rangeAdd(r, n, 0xFFFFFF00u, 0x100u);
    rangeAdd(r, n, 0x100u, 0x200u);
    assert(n == 1 && r[0].seq == 0xFFFFFF00u && r[0].end == 0x200u);
    assert(rangeDrain(r, n, 0xFFFFFF80u) == 0x200u && n == 0);
}

int main() {
    mergesNeighbours(); freshBlockGoesFirst(); forgetsOldestWhenFull(); drainStopsAtHole(); survivesWrap();
    puts("тест границ TCP пройден");
}
