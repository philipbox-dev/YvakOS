// ЫвакОС - куча ядра: kmalloc / kfree.
#pragma once
#include "../types.h"

namespace yvak::heap {
void init();
void* kmalloc(yvak::u64 size);
// То же, но с адресом того, кто просил: для учёта больших кусков (operator new, allocBytes).
void* kmallocFrom(yvak::u64 size, void* caller);
// Учёт больших кусков (от BIG_BYTES): кто держит память. Для `mem big` и замера в журнале.
inline constexpr yvak::u64 BIG_BYTES = 256ull << 10;
struct BigAlloc { void* ptr; yvak::u64 size; void* caller; };
int bigAllocs(BigAlloc* out, int cap);
void  kfree(void* ptr);

// Первый кусок и запас пустых кусков, который куча держит у себя, а не отдаёт pmm.
inline constexpr yvak::u64 FIRST_ARENA_BYTES = 64ull << 20, SPARE_BYTES = 64ull << 20;
yvak::u64 totalBytes();
yvak::u64 usedBytes();
}
