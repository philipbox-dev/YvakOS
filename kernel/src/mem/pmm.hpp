// ЫвакОС - менеджер физической памяти (битовая карта кадров по 4 КиБ).
#pragma once
#include "../types.h"

struct limine_memmap_response;

namespace yvak::pmm {

constexpr yvak::u64 PAGE = 4096;

void init(yvak::u64 hhdmOffset, const limine_memmap_response* memmap);

yvak::u64 alloc();                       // вернуть физ. адрес кадра (0 - нет памяти)
yvak::u64 allocContiguous(yvak::u64 n);  // n подряд идущих кадров (физ. адрес начала)
void free(yvak::u64 phys);

yvak::u64 hhdm();                        // смещение прямого отображения памяти
void* phys2virt(yvak::u64 phys);         // доступ к физ. памяти через HHDM

yvak::u64 totalFrames();
yvak::u64 usedFrames();
yvak::u64 totalBytes();
yvak::u64 freeBytes();

} // namespace yvak::pmm
