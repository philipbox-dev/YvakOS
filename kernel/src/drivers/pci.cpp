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

Device find(u8 classCode, u8 subclass, u8 progif) {
    for (u16 bus = 0; bus < 256; ++bus)
        for (u8 slot = 0; slot < 32; ++slot)
            for (u8 func = 0; func < 8; ++func) {
                u32 id = read32(bus, slot, func, 0x00);
                u16 vendor = id & 0xFFFF;
                if (vendor == 0xFFFF) continue;
                u32 cls = read32(bus, slot, func, 0x08);
                u8 cc = (cls >> 24) & 0xFF, sc = (cls >> 16) & 0xFF, pi = (cls >> 8) & 0xFF;
                if (cc == classCode && sc == subclass &&
                    (progif == 0xFF || pi == progif)) {
                    Device d;
                    d.bus = bus; d.slot = slot; d.func = func;
                    d.vendor = vendor; d.device = id >> 16;
                    d.classCode = cc; d.subclass = sc; d.progif = pi;
                    d.valid = true;
                    return d;
                }
            }
    return {};
}

int findAll(u8 classCode, u8 subclass, u8 progif, Device* out, int max) {
    int n = 0;
    for (u16 bus = 0; bus < 256 && n < max; ++bus)
        for (u8 slot = 0; slot < 32 && n < max; ++slot)
            for (u8 func = 0; func < 8 && n < max; ++func) {
                u32 id = read32(bus, slot, func, 0x00);
                if ((id & 0xFFFF) == 0xFFFF) continue;
                u32 cls = read32(bus, slot, func, 0x08);
                u8 cc = (cls >> 24) & 0xFF, sc = (cls >> 16) & 0xFF, pi = (cls >> 8) & 0xFF;
                if (cc == classCode && sc == subclass && (progif == 0xFF || pi == progif)) {
                    Device& d = out[n++];
                    d.bus = bus; d.slot = slot; d.func = func;
                    d.vendor = id & 0xFFFF; d.device = id >> 16;
                    d.classCode = cc; d.subclass = sc; d.progif = pi; d.valid = true;
                }
            }
    return n;
}

u64 bar(const Device& d, int index) {
    u8 off = 0x10 + index * 4;
    u32 lo = read32(d.bus, d.slot, d.func, off);
    if (lo & 1) return lo & ~0x3u;            // I/O BAR
    u64 base = lo & ~0xFu;
    if (((lo >> 1) & 3) == 2) {               // 64-битный BAR
        u64 hi = read32(d.bus, d.slot, d.func, off + 4);
        base |= hi << 32;
    }
    return base;
}

void enableBusMaster(const Device& d) {
    u32 cmd = read32(d.bus, d.slot, d.func, 0x04);
    cmd |= (1 << 2) | (1 << 1);               // bus master + memory space
    write32(d.bus, d.slot, d.func, 0x04, cmd);
}

} // namespace yvak::pci
