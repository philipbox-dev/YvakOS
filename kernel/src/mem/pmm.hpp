// ЫвакОС - менеджер физической памяти (битовая карта кадров по 4 КиБ).
#pragma once
#include "../types.h"

struct limine_memmap_response;

namespace yvak::pmm {
constexpr yvak::u64 PAGE = 4096;

void init(yvak::u64 hhdmOffset, const limine_memmap_response* memmap);

yvak::u64 alloc();
int  allocMany(yvak::u64* out, int n);          // до n страниц за один замок
void freeMany(const yvak::u64* phys, int n);
// Страница ниже заданного физического адреса: нужна железу, которое умеет
// адресовать только 32 бита.
yvak::u64 allocBelow(yvak::u64 limit);
yvak::u64 allocContiguous(yvak::u64 n);
yvak::u64 allocContiguousBelow(yvak::u64 n, yvak::u64 limit);
void free(yvak::u64 phys);
// Вернуть n страниц подряд, взятых allocContiguous.
void freeContiguous(yvak::u64 phys, yvak::u64 n);

yvak::u64 hhdm();
void* phys2virt(yvak::u64 phys);

yvak::u64 totalFrames();
yvak::u64 usedFrames();
yvak::u64 totalBytes();
yvak::u64 freeBytes();
}
