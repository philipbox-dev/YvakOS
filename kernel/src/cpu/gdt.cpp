// ЫвакОС - GDT для long mode: ядро (ring0), пользователь (ring3) и TSS.
#include "gdt.hpp"
#include "smp.hpp"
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
    Entry   e[5];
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

GdtAll g_gdt[smp::MAX_CPU];
TSS    g_tss[smp::MAX_CPU];
Gdtr   g_gdtr[smp::MAX_CPU];

alignas(16) u8 g_kstack[16384];

Entry mk(u8 access, u8 gran) {
    Entry e{};
    e.limit_low = 0; e.base_low = 0; e.base_mid = 0;
    e.access = access; e.gran = gran; e.base_high = 0;
    return e;
}
}

void setKernelStack(u64 rsp0) { g_tss[smp::index()].rsp0 = rsp0; }
void* tssOf(int cpu) { return cpu >= 0 && cpu < smp::MAX_CPU ? &g_tss[cpu] : nullptr; }
u64 kernelStackTop() { return g_tss[0].rsp0; }

int cpuIndex() {
    // Ядро, назовись!
    struct [[gnu::packed]] { u16 limit; u64 base; } d;
    asm volatile("sgdt %0" : "=m"(d));
    u64 off = d.base - reinterpret_cast<u64>(&g_gdt[0]);
    u64 i = off / sizeof(GdtAll);
    return off % sizeof(GdtAll) == 0 && i < (u64)smp::MAX_CPU ? (int)i : 0;
}

namespace {
void build(int cpu, u64 rsp0) {
    GdtAll& g = g_gdt[cpu];
    TSS& tss = g_tss[cpu];
    g.e[0] = mk(0x00, 0x00);
    g.e[1] = mk(0x9A, 0x20);
    g.e[2] = mk(0x92, 0x00);
    g.e[3] = mk(0xFA, 0x20);
    g.e[4] = mk(0xF2, 0x00);

    memset(&tss, 0, sizeof(tss));
    tss.rsp0 = rsp0;
    // Капиталисты желают нам смерти
    tss.iopb = sizeof(TSS);

    u64 base = reinterpret_cast<u64>(&tss);
    u32 limit = sizeof(TSS) - 1;
    g.tss = {};
    g.tss.limit_low = limit & 0xFFFF;
    g.tss.base_low  = base & 0xFFFF;
    g.tss.base_mid  = (base >> 16) & 0xFF;
    g.tss.access    = 0x89;
    g.tss.gran      = (limit >> 16) & 0x0F;
    g.tss.base_high = (base >> 24) & 0xFF;
    g.tss.base_upper= (base >> 32) & 0xFFFFFFFF;
    g.tss.zero      = 0;

    g_gdtr[cpu].limit = sizeof(g) - 1;
    g_gdtr[cpu].base  = reinterpret_cast<u64>(&g);
    gdt_flush(&g_gdtr[cpu]);

    asm volatile("ltr %w0" :: "r"((u16)TSS_SEL));
}
}

void init() { build(0, reinterpret_cast<u64>(&g_kstack[sizeof(g_kstack)])); }
void initCpu(int cpu) { build(cpu, 0); }
}
