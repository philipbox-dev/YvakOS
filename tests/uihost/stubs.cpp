// Заглушки ядра для сборки ui/ под хост.
#include <cstdlib>
#include <cstdio>
#include "mem/heap.hpp"
namespace yvak::heap {
void* kmalloc(u64 n) { return std::calloc(1, n); }
void kfree(void* p) { std::free(p); }
u64 totalBytes() { return 0; }
u64 usedBytes() { return 0; }
}
