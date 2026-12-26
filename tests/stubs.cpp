// Заглушки ядерных зависимостей, чтобы framebuffer.cpp собрался под хост.

#include "../kernel/src/mem/pmm.hpp"
#include "../kernel/src/cpu/pit.hpp"
namespace yvak::pit { u64 ticks() { return 0; } }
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
