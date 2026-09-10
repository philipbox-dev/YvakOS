// ЫвакОС - реализация PIT.
#include "pit.hpp"
#include "pic.hpp"
#include "../io.h"

namespace yvak::pit {

using namespace yvak::io;

namespace {
constexpr u32 BASE = 1193182;
volatile u64 g_ticks = 0;
u32 g_hz = 100;
}

void init(u32 hz) {
    if (hz == 0) hz = 100;
    g_hz = hz;
    u32 divisor = BASE / hz;
    outb(0x43, 0x36);                       // канал 0, режим 3, lo/hi
    outb(0x40, (u8)(divisor & 0xFF));
    outb(0x40, (u8)((divisor >> 8) & 0xFF));
    pic::setMask(0, false);                 // размаскировать IRQ0
}

void tick()   { g_ticks = g_ticks + 1; }
u64 ticks()   { return g_ticks; }
u32 hz()      { return g_hz; }

} // namespace yvak::pit
