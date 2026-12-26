// Заглушки для хостового теста драйвера мыши: железа нет, время двигает тест.
#include "../kernel/src/drivers/ps2.hpp"
#include "../kernel/src/cpu/pit.hpp"
#include "../kernel/src/cpu/pic.hpp"
#include "../kernel/src/cpu/interrupts.hpp"
#include "../kernel/src/lib/klog.hpp"
#include "../kernel/src/drivers/hwinfo.hpp"
#include <cstdio>
#include <cstdarg>

yvak::u64 g_ticks = 0;

// tscHz = 0: драйвер ждёт по числу чтений порта, как раньше, тест времени не видит.
namespace yvak::hw {
const Cpu& cpu() { static Cpu c{}; return c; }
}

namespace yvak::ps2 {
void init() {}
bool present() { return true; }
void waitWrite() {}
void waitRead() {}
void writeMouse(yvak::u8) {}
void kbdPort(bool) {}
yvak::u8 read() { return 0; }
}
namespace yvak::pit {
void init(yvak::u32) {}
void tick() {}
yvak::u64 ticks() { return g_ticks; }
yvak::u32 hz() { return 1000; }
}
namespace yvak::pic {
void remap() {}
void eoi(yvak::u8) {}
void setMask(yvak::u8, bool) {}
}
namespace yvak::interrupts {
void enable() {}
void disable() {}
void registerHandler(yvak::u8, Handler) {}
}
namespace yvak::klog {
void f(const char* fmt, ...) { va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a); }
}
