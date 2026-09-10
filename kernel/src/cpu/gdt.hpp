// ЫвакОС - глобальная таблица дескрипторов (GDT) + TSS.
#pragma once
#include "../types.h"

namespace yvak::gdt {

// Селекторы сегментов.
constexpr unsigned KERNEL_CODE = 0x08;
constexpr unsigned KERNEL_DATA = 0x10;
constexpr unsigned USER_CODE   = 0x18;   // |3 = 0x1B
constexpr unsigned USER_DATA   = 0x20;   // |3 = 0x23
constexpr unsigned TSS_SEL     = 0x28;

void init();
void setKernelStack(yvak::u64 rsp0);    // обновить RSP0 в TSS (для переходов ring3->ring0)
yvak::u64 kernelStackTop();             // текущий RSP0 (вершина стека ядра)

} // namespace yvak::gdt
