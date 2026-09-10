// ЫвакОС - GDT для long mode: ядро (ring0), пользователь (ring3) и TSS.
#include "gdt.hpp"
#include "../types.h"
#include "../lib/string.h"

extern "C" void gdt_flush(void* gdtr);

namespace yvak::gdt {

namespace {

struct [[gnu::packed]] Entry {
    u16 limit_low;
    u16 base_low;
    u8  base_mid;
    u8  access;
    u8  gran;
    u8  base_high;
};

struct [[gnu::packed]] TssDesc {
    u16 limit_low;
    u16 base_low;
    u8  base_mid;
    u8  access;
    u8  gran;
    u8  base_high;
    u32 base_upper;
    u32 zero;
};

struct [[gnu::packed]] GdtAll {
    Entry   e[5];     // null, kcode, kdata, ucode, udata
    TssDesc tss;
};

struct [[gnu::packed]] TSS {
    u32 reserved0;
    u64 rsp0, rsp1, rsp2;
    u64 reserved1;
    u64 ist[7];
    u64 reserved2;
    u16 reserved3;
    u16 iopb;
};

struct [[gnu::packed]] Gdtr {
    u16 limit;
    u64 base;
};

GdtAll g_gdt;
TSS    g_tss;
Gdtr   g_gdtr;

// Стек ядра для прерываний/системных вызовов из кольца 3.
alignas(16) u8 g_kstack[16384];

Entry mk(u8 access, u8 gran) {
    Entry e{};
    e.limit_low = 0; e.base_low = 0; e.base_mid = 0;
    e.access = access; e.gran = gran; e.base_high = 0;
    return e;
}

} // namespace

void setKernelStack(u64 rsp0) { g_tss.rsp0 = rsp0; }
u64 kernelStackTop() { return g_tss.rsp0; }

void init() {
    g_gdt.e[0] = mk(0x00, 0x00);   // null
    g_gdt.e[1] = mk(0x9A, 0x20);   // код ядра (ring0, long)
    g_gdt.e[2] = mk(0x92, 0x00);   // данные ядра
    g_gdt.e[3] = mk(0xFA, 0x20);   // код пользователя (ring3, long)
    g_gdt.e[4] = mk(0xF2, 0x00);   // данные пользователя (ring3)

    // TSS.
    memset(&g_tss, 0, sizeof(g_tss));
    g_tss.rsp0 = reinterpret_cast<u64>(&g_kstack[sizeof(g_kstack)]);
    g_tss.iopb = sizeof(TSS);

    u64 base = reinterpret_cast<u64>(&g_tss);
    u32 limit = sizeof(TSS) - 1;
    g_gdt.tss = {};
    g_gdt.tss.limit_low = limit & 0xFFFF;
    g_gdt.tss.base_low  = base & 0xFFFF;
    g_gdt.tss.base_mid  = (base >> 16) & 0xFF;
    g_gdt.tss.access    = 0x89;                 // present, 64-bit available TSS
    g_gdt.tss.gran      = (limit >> 16) & 0x0F;
    g_gdt.tss.base_high = (base >> 24) & 0xFF;
    g_gdt.tss.base_upper= (base >> 32) & 0xFFFFFFFF;
    g_gdt.tss.zero      = 0;

    g_gdtr.limit = sizeof(g_gdt) - 1;
    g_gdtr.base  = reinterpret_cast<u64>(&g_gdt);
    gdt_flush(&g_gdtr);

    asm volatile("ltr %w0" :: "r"((u16)TSS_SEL));
}

} // namespace yvak::gdt
