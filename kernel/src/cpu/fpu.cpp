// ЫвакОС - включение FPU/SSE и сохранение их состояния.
#include "fpu.hpp"
#include "../lib/string.h"

namespace yvak::fpu {

namespace {

bool g_ok = false;

// Эталонное состояние: снимается один раз сразу после fninit + ldmxcsr, и
// копируется каждому новому потоку. Нулями это заполнять нельзя: в образе
// FXSAVE лежит MXCSR, а MXCSR = 0 означает "все исключения SSE размаскированы",
// и первое же денормализованное число уронит систему в #XM.
alignas(STATE_ALIGN) u8 g_template[STATE_SIZE];

inline void cpuid(u32 leaf, u32& a, u32& b, u32& c, u32& d) {
    asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(leaf), "c"(0));
}

} // namespace

bool available() { return g_ok; }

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
    cr0 &= ~(1ull << 2);    // EM = 0: команды x87/SSE выполняются, а не ловятся
    cr0 |=  (1ull << 1);    // MP = 1
    cr0 &= ~(1ull << 3);    // TS = 0: не хотим ловушку на первое обращение
    asm volatile("mov %0, %%cr0" :: "r"(cr0) : "memory");

    u64 cr4;
    asm volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1ull << 9);     // OSFXSR: система умеет FXSAVE/FXRSTOR
    cr4 |= (1ull << 10);    // OSXMMEXCPT: исключения SSE приходят как #XM
    asm volatile("mov %0, %%cr4" :: "r"(cr4) : "memory");

    asm volatile("fninit");
    u32 mxcsr = 0x1F80;     // все исключения замаскированы, округление к ближайшему
    asm volatile("ldmxcsr %0" :: "m"(mxcsr));
    save(g_template);
    g_ok = true;
}

void initState(void* area) { memcpy(area, g_template, STATE_SIZE); }

void save(void* area) {
    asm volatile("fxsave (%0)" :: "r"(area) : "memory");
}

void restore(const void* area) {
    asm volatile("fxrstor (%0)" :: "r"(area) : "memory");
}

} // namespace yvak::fpu
