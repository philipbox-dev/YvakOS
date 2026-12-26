// ЫвакОС - включение FPU, SSE и AVX и сохранение их состояния (XSAVE, если есть, иначе
// FXSAVE). AVX нужен готовым программам Linux: libatomic, glibc и Skia выбирают AVX-ветки
// по CPUID, и без включённого состояния AVX (CR4.OSXSAVE, XCR0) падают на первой же.
#include "fpu.hpp"
#include "../lib/string.h"

namespace yvak::fpu {
namespace {
bool g_ok = false;
bool g_xsave = false, g_avx = false;
u64 g_mask = 0;                // XCR0
u32 g_size = 512;              // сколько занимает состояние

alignas(STATE_ALIGN) u8 g_template[STATE_SIZE];

inline void cpuid(u32 leaf, u32& a, u32& b, u32& c, u32& d) {
    asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(leaf), "c"(0));
}
}

bool available() { return g_ok; }
bool avx() { return g_avx; }
bool usesXsave() { return g_xsave; }
u64 xsaveMask() { return g_mask; }
u32 xsaveSize() { return g_size; }

// SMEP: ядро не исполняет код со страниц программ. Ошибка в ядре, прыгнувшая на адрес
// из рук программы, становится отказом страницы, а не исполнением чужого кода.
// Ядро и его данные целиком в верхней половине, страницы программ - в нижней.
void enableSmep() {
    u32 a, b, c, d;
    cpuid(0, a, b, c, d);
    if (a < 7) return;
    asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(7), "c"(0));
    constexpr u32 BIT_SMEP = 1u << 7;
    constexpr u64 CR4_SMEP = 1ull << 20;
    if (!(b & BIT_SMEP)) return;
    u64 cr4;
    asm volatile("mov %%cr4, %0" : "=r"(cr4));
    asm volatile("mov %0, %%cr4" :: "r"(cr4 | CR4_SMEP) : "memory");
}

// CR4.OSXSAVE и XCR0 на этом ядре процессора.
void enableXsave() {
    if (!g_xsave) return;
    u64 cr4;
    asm volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1ull << 18);
    asm volatile("mov %0, %%cr4" :: "r"(cr4) : "memory");
    asm volatile("xsetbv" :: "c"(0), "a"((u32)g_mask), "d"((u32)(g_mask >> 32)));
}

void probeXsave() {
    u32 a, b, c, d;
    cpuid(1, a, b, c, d);
    constexpr u32 BIT_XSAVE = 1u << 26, BIT_AVX = 1u << 28;
    if (!(c & BIT_XSAVE)) return;
    u32 xa, xb, xc, xd;
    cpuid(0xD, xa, xb, xc, xd);
    u64 supported = ((u64)xd << 32) | xa;
    g_mask = 3;                                        // x87 и SSE
    if ((c & BIT_AVX) && (supported & 4)) g_mask |= 4; // AVX (верхние половины YMM)
    g_xsave = true;
    enableXsave();
    cpuid(0xD, xa, xb, xc, xd);                        // EBX - размер для включённого XCR0
    if (xb > STATE_SIZE) { g_xsave = false; return; }  // не влезет: остаёмся на FXSAVE
    g_size = xb;
    g_avx = (g_mask & 4) != 0;
}

void init() {
    u32 a, b, c, d;
    cpuid(1, a, b, c, d);
    constexpr u32 BIT_FXSR = 1u << 24;
    constexpr u32 BIT_SSE  = 1u << 25;
    constexpr u32 BIT_SSE2 = 1u << 26;
    if (!(d & BIT_FXSR) || !(d & BIT_SSE) || !(d & BIT_SSE2)) {
        g_ok = false;
        return;
    }

    u64 cr0;
    asm volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1ull << 2);
    cr0 |=  (1ull << 1);
    cr0 &= ~(1ull << 3);
    asm volatile("mov %0, %%cr0" :: "r"(cr0) : "memory");

    u64 cr4;
    asm volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1ull << 9);
    cr4 |= (1ull << 10);
    asm volatile("mov %0, %%cr4" :: "r"(cr4) : "memory");
    // я бы такие инструкции не выполнял
    probeXsave();
    asm volatile("fninit");
    u32 mxcsr = 0x1F80;
    asm volatile("ldmxcsr %0" :: "m"(mxcsr));
    memset(g_template, 0, sizeof(g_template));
    save(g_template);
    g_ok = true;
    enableSmep();
}

// На остальных ядрах шаблон уже снят, нужно только включить SSE.
void initCpu() {
    if (!g_ok) return;
    u64 cr0;
    asm volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1ull << 2);
    cr0 |=  (1ull << 1);
    cr0 &= ~(1ull << 3);
    asm volatile("mov %0, %%cr0" :: "r"(cr0) : "memory");
    u64 cr4;
    asm volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1ull << 9) | (1ull << 10);
    asm volatile("mov %0, %%cr4" :: "r"(cr4) : "memory");
    enableSmep();
    enableXsave();
    asm volatile("fninit");
    u32 mxcsr = 0x1F80;
    asm volatile("ldmxcsr %0" :: "m"(mxcsr));
}

void initState(void* area) { memcpy(area, g_template, g_size > 576 ? g_size : 576); }

void save(void* area) {
    if (g_xsave) asm volatile("xsave (%0)" :: "r"(area), "a"(0xFFFFFFFFu), "d"(0xFFFFFFFFu) : "memory");
    else asm volatile("fxsave (%0)" :: "r"(area) : "memory");
}

void restore(const void* area) {
    if (g_xsave) asm volatile("xrstor (%0)" :: "r"(area), "a"(0xFFFFFFFFu), "d"(0xFFFFFFFFu) : "memory");
    else asm volatile("fxrstor (%0)" :: "r"(area) : "memory");
}
}
