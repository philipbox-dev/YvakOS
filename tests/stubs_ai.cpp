// Заглушка PMM для хостового теста ai/: таблицу слияний токенизатора выделяем
// обычным malloc и раздаём "физические адреса", совпадающие с виртуальными.
#include "../kernel/src/mem/pmm.hpp"
#include <cstdlib>

namespace yvak::pmm {
u64 alloc() { return allocContiguous(1); }
u64 allocContiguous(u64 n) {
    void* p = aligned_alloc(PAGE, n * PAGE);
    return reinterpret_cast<u64>(p);
}
void free(u64 phys) { std::free(reinterpret_cast<void*>(phys)); }
u64 hhdm() { return 0; }
void* phys2virt(u64 phys) { return reinterpret_cast<void*>(phys); }
u64 totalFrames() { return 0; }
u64 usedFrames() { return 0; }
u64 totalBytes() { return 0; }
u64 freeBytes() { return 0; }
void init(u64, const limine_memmap_response*) {}
}
