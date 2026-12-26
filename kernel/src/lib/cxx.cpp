// ЫвакОС - минимальная поддержка C++ в ядре: new/delete, чисто виртуальные

#include "../types.h"
#include "../mem/heap.hpp"

using yvak::usize;

void* operator new(usize n) { return yvak::heap::kmallocFrom(n ? n : 1, __builtin_return_address(0)); }
void* operator new[](usize n) { return yvak::heap::kmallocFrom(n ? n : 1, __builtin_return_address(0)); }
void operator delete(void* p) noexcept { yvak::heap::kfree(p); }
void operator delete[](void* p) noexcept { yvak::heap::kfree(p); }
void operator delete(void* p, usize) noexcept { yvak::heap::kfree(p); }
void operator delete[](void* p, usize) noexcept { yvak::heap::kfree(p); }

extern "C" {
void* __dso_handle = nullptr;

int __cxa_atexit(void (*)(void*), void*, void*) { return 0; }
void __cxa_pure_virtual() { for (;;) asm volatile("cli; hlt"); }

typedef void (*Ctor)();
extern Ctor __init_array_start[];
extern Ctor __init_array_end[];
void yvak_run_ctors() {
    for (Ctor* c = __init_array_start; c < __init_array_end; ++c) (*c)();
}
}
