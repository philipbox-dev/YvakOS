// ЫвакОС - глобальная таблица дескрипторов (GDT) + TSS.
#pragma once
#include "../types.h"

namespace yvak::gdt {
constexpr unsigned KERNEL_CODE = 0x08;
constexpr unsigned KERNEL_DATA = 0x10;
constexpr unsigned USER_CODE   = 0x18;
constexpr unsigned USER_DATA   = 0x20;
constexpr unsigned TSS_SEL     = 0x28;

void init();
void setKernelStack(yvak::u64 rsp0);
void initCpu(int cpu);    // своя GDT и TSS на каждое ядро, в TSS лежит его стек ядра
yvak::u64 kernelStackTop();
// TSS ядра процессора: на него смотрит KERNEL_GS_BASE (вход syscall берёт оттуда стек).
void* tssOf(int cpu);
// Номер ядра процессора по его GDT (у каждого ядра своя): sgdt дешевле чтения APIC.
// До своей GDT (ранняя загрузка) - 0.
int cpuIndex();
}
