// Заглушки ядерных зависимостей, чтобы framebuffer.cpp собрался под хост.
// Двойная буферизация в тестах не включается, поэтому pmm тут не вызывается.
#include "../kernel/src/mem/pmm.hpp"
namespace yvak::pmm {
u64 alloc() { return 0; }
u64 allocContiguous(u64) { return 0; }
void free(u64) {}
u64 hhdm() { return 0; }
void* phys2virt(u64) { return nullptr; }
u64 totalFrames() { return 0; }
u64 usedFrames() { return 0; }
u64 totalBytes() { return 0; }
u64 freeBytes() { return 0; }
void init(u64, const limine_memmap_response*) {}
}
