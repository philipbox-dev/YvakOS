// ЫвакОС - учёт памяти, см. meminfo.hpp.
#include "meminfo.hpp"
#include "pmm.hpp"
#include "heap.hpp"
#include "../lx/lx.hpp"

namespace yvak::meminfo {
u64 total() { return pmm::totalBytes(); }

u64 cache() {
    u64 heapIdle = heap::totalBytes() > heap::usedBytes() ? heap::totalBytes() - heap::usedBytes() : 0;
    return lx::fileCacheBytes() + heapIdle;
}

u64 used() {
    u64 t = total(), f = pmm::freeBytes(), c = cache();
    return t > f + c ? t - f - c : 0;
}

u64 available() { return total() - used(); }

int usedPct() {
    u64 t = total();
    return t ? (int)(used() * 100 / t) : 0;
}
}
