// ЫвакОС - реализация PIT.
#include "pit.hpp"
#include "pic.hpp"
#include "../io.h"
#include "../power.hpp"

namespace yvak::pit {
using namespace yvak::io;

namespace {
constexpr u32 BASE = 1193182;
volatile u64 g_ticks = 0;
Hook volatile g_hook = nullptr;
u32 g_hz = 100;
}

void init(u32 hz) {
    if (hz == 0) hz = 100;
    g_hz = hz;
    u32 divisor = BASE / hz;
    outb(0x43, 0x36);
    outb(0x40, (u8)(divisor & 0xFF));
    outb(0x40, (u8)((divisor >> 8) & 0xFF));
    pic::setMask(0, false);
}

void tick() {
    g_ticks = g_ticks + 1;
    if (Hook h = g_hook) h(g_ticks);
}
void setHook(Hook hook) { g_hook = hook; }
u64 ticks()   { return g_ticks; }
u32 hz()      { return g_hz; }

namespace {
void cpuid(u32 leaf, u32& a, u32& b, u32& c, u32& d) {
    asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(leaf), "c"(0));
}
u64 rdtsc() { u32 lo, hi; asm volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }
// Частота TSC по CPUID 0x15 и 0x16 (Intel). 0, если процессор её не называет.
u64 tscHzFromCpuid() {
    u32 a, b, c, d;
    cpuid(0, a, b, c, d);
    u32 maxLeaf = a;
    if (maxLeaf >= 0x15) {
        cpuid(0x15, a, b, c, d);
        if (a && b && c) return (u64)c * b / a;
    }
    if (maxLeaf >= 0x16) {
        cpuid(0x16, a, b, c, d);
        if (a & 0xFFFF) return (u64)(a & 0xFFFF) * 1000000ull;
    }
    return 0;
}
}

void spinMs(u32 ms) {
    if (power::pmDelayUs((u64)ms * 1000)) return;
    if (u64 hz = tscHzFromCpuid()) {
        u64 end = rdtsc() + hz / 1000 * ms;
        while (rdtsc() < end) asm volatile("pause");
        return;
    }
    // Ни таймера ACPI, ни частоты: грубо, примерно 3 ГГц.
    u64 end = rdtsc() + 3000000ull * ms;
    while (rdtsc() < end) asm volatile("pause");
}

bool alive(u32 maxMs) {
    u64 t0 = g_ticks;
    for (u32 i = 0; i < maxMs; ++i) {
        if (g_ticks != t0) return true;
        spinMs(1);
    }
    return g_ticks != t0;
}
}
