// ЫвакОС - реализация PCI.
#include "pci.hpp"
#include "../io.h"

namespace yvak::pci {
using namespace yvak::io;
using namespace yvak;

namespace {
u32 addr(u8 bus, u8 slot, u8 func, u8 off) {
    return 0x80000000u | ((u32)bus << 16) | ((u32)slot << 11) |
           ((u32)func << 8) | (off & 0xFC);
}
}

u32 read32(u8 bus, u8 slot, u8 func, u8 off) {
    outl(0xCF8, addr(bus, slot, func, off));
    return inl(0xCFC);
}
void write32(u8 bus, u8 slot, u8 func, u8 off, u32 v) {
    outl(0xCF8, addr(bus, slot, func, off));
    outl(0xCFC, v);
}

// Раньше find и findAll каждый раз перебирали все 256 шин по 32 слота по 8 функций:
// 65 тысяч чтений через 0xCF8, а при загрузке их зовут почти двадцать раз. Под QEMU это
// секунды, на железе тоже заметно. Теперь шина обходится один раз, функции 1-7 читаются
// только у многофункциональных устройств, а дальше поиск идёт по готовой таблице.
// Устройства PCI на ходу у нас не появляются, класс устройства не меняется.
namespace {
constexpr int MAX_DEVICES = 256;
Device g_devices[MAX_DEVICES];
int g_count = 0;
volatile int g_scan = 0;   // 0 - не обходили, 1 - обходит кто-то, 2 - готово

void addDevice(u8 bus, u8 slot, u8 func, u32 id) {
    if (g_count >= MAX_DEVICES) return;
    u32 cls = read32(bus, slot, func, 0x08);
    Device& d = g_devices[g_count++];
    d.bus = bus; d.slot = slot; d.func = func;
    d.vendor = id & 0xFFFF; d.device = id >> 16;
    d.classCode = (cls >> 24) & 0xFF; d.subclass = (cls >> 16) & 0xFF; d.progif = (cls >> 8) & 0xFF;
    d.valid = true;
}

void scanOnce() {
    int expected = 0;
    if (__atomic_load_n(&g_scan, __ATOMIC_ACQUIRE) == 2) return;
    if (!__atomic_compare_exchange_n(&g_scan, &expected, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&g_scan, __ATOMIC_ACQUIRE) != 2) asm volatile("pause");
        return;
    }
    for (u16 bus = 0; bus < 256; ++bus)
        for (u8 slot = 0; slot < 32; ++slot) {
            u32 id = read32((u8)bus, slot, 0, 0x00);
            if ((id & 0xFFFF) == 0xFFFF) continue;
            addDevice((u8)bus, slot, 0, id);
            bool multi = (read32((u8)bus, slot, 0, 0x0C) >> 16) & 0x80;
            for (u8 func = 1; multi && func < 8; ++func) {
                u32 fid = read32((u8)bus, slot, func, 0x00);
                if ((fid & 0xFFFF) != 0xFFFF) addDevice((u8)bus, slot, func, fid);
            }
        }
    __atomic_store_n(&g_scan, 2, __ATOMIC_RELEASE);
}

bool matches(const Device& d, u8 classCode, u8 subclass, u8 progif) {
    return d.classCode == classCode && d.subclass == subclass && (progif == 0xFF || d.progif == progif);
}
}

Device find(u8 classCode, u8 subclass, u8 progif) {
    scanOnce();
    for (int i = 0; i < g_count; ++i)
        if (matches(g_devices[i], classCode, subclass, progif)) return g_devices[i];
    return {};
}

int findAll(u8 classCode, u8 subclass, u8 progif, Device* out, int max) {
    scanOnce();
    int n = 0;
    for (int i = 0; i < g_count && n < max; ++i)
        if (matches(g_devices[i], classCode, subclass, progif)) out[n++] = g_devices[i];
    return n;
}

u64 bar(const Device& d, int index) {
    u8 off = 0x10 + index * 4;
    u32 lo = read32(d.bus, d.slot, d.func, off);
    if (lo & 1) return lo & ~0x3u;
    u64 base = lo & ~0xFu;
    if (((lo >> 1) & 3) == 2) {
        u64 hi = read32(d.bus, d.slot, d.func, off + 4);
        base |= hi << 32;
    }
    return base;
}

void enableBusMaster(const Device& d) {
    u32 cmd = read32(d.bus, d.slot, d.func, 0x04);
    cmd |= (1 << 2) | (1 << 1);
    write32(d.bus, d.slot, d.func, 0x04, cmd);
}
}
