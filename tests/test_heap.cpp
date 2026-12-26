// ЫвакОС - рост кучи: новые куски у pmm и слияние только вплотную.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "mem/heap.hpp"
#include "mem/pmm.hpp"

using namespace yvak;

// Подделка pmm: физический адрес равен виртуальному, куски берутся у malloc.
namespace {
u64 g_freeBytes = 4ull << 30;
int g_arenas = 0;
}

namespace yvak::pmm {
u64 allocContiguous(u64 n) {
    if (n * PAGE > g_freeBytes) return 0;
    void* p = aligned_alloc(PAGE, n * PAGE);
    if (!p) return 0;
    g_freeBytes -= n * PAGE;
    ++g_arenas;
    return reinterpret_cast<u64>(p);
}
void freeContiguous(u64 phys, u64 n) {
    std::free(reinterpret_cast<void*>(phys));
    g_freeBytes += n * PAGE;
    --g_arenas;
}
void* phys2virt(u64 phys) { return reinterpret_cast<void*>(phys); }
u64 freeBytes() { return g_freeBytes; }
}

static void growsWhenFirstArenaRunsOut() {
    int before = g_arenas;
    u64 first = heap::totalBytes();
    std::vector<void*> big;
    // Больше первого куска: раньше на этом месте kmalloc отвечал нулём.
    for (u64 got = 0; got < first + (64ull << 20); got += 40ull << 20) {
        void* p = heap::kmalloc(40ull << 20);
        assert(p);
        big.push_back(p);
    }
    assert(g_arenas > before);
    assert(heap::totalBytes() > first);
    for (void* p : big) heap::kfree(p);
    assert(heap::usedBytes() == 0);
}

// После освобождения всё переиспользуется: слияние не склеило куски через дыру.
static void freedArenasAreReusedWithoutCorruption() {
    std::vector<void*> small;
    for (int i = 0; i < 2000; ++i) {
        void* p = heap::kmalloc(4096 + (u64)i * 16);
        assert(p);
        static_cast<unsigned char*>(p)[0] = (unsigned char)i;
        small.push_back(p);
    }
    for (size_t i = 0; i < small.size(); i += 2) heap::kfree(small[i]);
    for (size_t i = 1; i < small.size(); i += 2) {
        assert(static_cast<unsigned char*>(small[i])[0] == (unsigned char)i);
        heap::kfree(small[i]);
    }
    assert(heap::usedBytes() == 0);
    int arenas = g_arenas;
    void* again = heap::kmalloc(40ull << 20);
    assert(again);
    assert(g_arenas == arenas);
    heap::kfree(again);
}

static void keepsReserveForHardware() {
    u64 saved = g_freeBytes;
    g_freeBytes = 256ull << 20;
    void* p = heap::kmalloc(8ull << 30);
    assert(!p);
    g_freeBytes = saved;
}

// Стол в простое не должен держать гигабайт: первый кусок небольшой.
static void startsSmall() {
    assert(heap::totalBytes() <= heap::FIRST_ARENA_BYTES);
}

// Опустевшие куски уходят обратно в pmm: память нужна программам Linux. Небольшой запас
// остаётся, чтобы открытие и закрытие окна не дёргало pmm туда-сюда.
static void returnsEmptyArenasToPmm() {
    u64 freeBefore = g_freeBytes, totalBefore = heap::totalBytes();
    std::vector<void*> big;
    for (int i = 0; i < 8; ++i) { void* p = heap::kmalloc(40ull << 20); assert(p); big.push_back(p); }
    assert(heap::totalBytes() > totalBefore + (200ull << 20));
    for (void* p : big) heap::kfree(p);
    assert(heap::usedBytes() == 0);
    assert(heap::totalBytes() <= totalBefore + heap::SPARE_BYTES + (40ull << 20));
    assert(g_freeBytes + heap::SPARE_BYTES + (40ull << 20) >= freeBefore);
    // После возврата куча работает как прежде.
    void* p = heap::kmalloc(1 << 20);
    assert(p);
    heap::kfree(p);
}

int main() {
    heap::init();
    startsSmall();
    returnsEmptyArenasToPmm();
    growsWhenFirstArenaRunsOut();
    freedArenasAreReusedWithoutCorruption();
    keepsReserveForHardware();
    std::puts("heap: ok");
}
