// ЫвакОС - реализация AHCI: все SATA-диски контроллера, LBA48 READ/WRITE DMA EXT,

#include "ahci.hpp"
#include "pci.hpp"
#include "../mem/pmm.hpp"
#include "../mem/vmm.hpp"
#include "../lib/string.h"

namespace yvak::ahci {
using namespace yvak;

namespace {
constexpr u32 PXCMD_ST = 0x0001, PXCMD_FRE = 0x0010, PXCMD_FR = 0x4000, PXCMD_CR = 0x8000;

constexpr u32 TFD_BSY = 0x80, TFD_DRQ = 0x08;
constexpr u32 MAX_SECT = 128;

struct Port {
    volatile u8* abar = nullptr;
    int  port = -1;
    u64  clbPhys = 0, fbPhys = 0, ctPhys = 0;
    u64  bufPhys = 0;
    u8*  buf = nullptr;
    u64  sectors = 0;
    char model[41] = {};
};

Port g_disk[MAX_DISKS];
int  g_ndisk = 0;

inline volatile u32* reg(volatile u8* abar, u64 off) { return reinterpret_cast<volatile u32*>(abar + off); }
inline volatile u32* preg(const Port& d, u64 off)    { return reinterpret_cast<volatile u32*>(d.abar + 0x100 + d.port * 0x80 + off); }

void portStop(Port& d) {
    *preg(d, 0x18) &= ~(PXCMD_ST | PXCMD_FRE);
    for (int i = 0; i < 1000000; ++i)
        if (!(*preg(d, 0x18) & (PXCMD_FR | PXCMD_CR))) break;
}
void portStart(Port& d) {
    for (int i = 0; i < 1000000; ++i)
        if (!(*preg(d, 0x18) & PXCMD_CR)) break;
    *preg(d, 0x18) |= PXCMD_FRE;
    *preg(d, 0x18) |= PXCMD_ST;
}

bool rebase(Port& d) {
    portStop(d);
    d.clbPhys = pmm::alloc(); d.fbPhys = pmm::alloc(); d.ctPhys = pmm::alloc();
    d.bufPhys = pmm::allocContiguous(MAX_SECT * 512 / 4096);
    if (!d.clbPhys || !d.fbPhys || !d.ctPhys || !d.bufPhys) return false;
    memset(pmm::phys2virt(d.clbPhys), 0, 4096);
    memset(pmm::phys2virt(d.fbPhys), 0, 4096);
    memset(pmm::phys2virt(d.ctPhys), 0, 4096);
    d.buf = reinterpret_cast<u8*>(pmm::phys2virt(d.bufPhys));

    *preg(d, 0x00) = (u32)(d.clbPhys & 0xFFFFFFFF);
    *preg(d, 0x04) = (u32)(d.clbPhys >> 32);
    *preg(d, 0x08) = (u32)(d.fbPhys & 0xFFFFFFFF);
    *preg(d, 0x0C) = (u32)(d.fbPhys >> 32);

    u32* clb = reinterpret_cast<u32*>(pmm::phys2virt(d.clbPhys));
    clb[2] = (u32)(d.ctPhys & 0xFFFFFFFF);
    clb[3] = (u32)(d.ctPhys >> 32);

    *preg(d, 0x10) = 0xFFFFFFFF;
    *preg(d, 0x30) = 0xFFFFFFFF;
    portStart(d);
    return true;
}

bool issue(Port& d, u8 cmd, u64 lba, u32 count, bool write) {
    *preg(d, 0x10) = 0xFFFFFFFF;
    u32 bytes = cmd == 0xEC ? 512 : count * 512;

    u32* clb = reinterpret_cast<u32*>(pmm::phys2virt(d.clbPhys));
    u32 dw0 = 5;
    if (write) dw0 |= (1 << 6);
    dw0 |= (1u << 16);
    clb[0] = dw0;
    clb[1] = 0;

    u8* ct = reinterpret_cast<u8*>(pmm::phys2virt(d.ctPhys));
    memset(ct, 0, 256);

    u32* prdt = reinterpret_cast<u32*>(ct + 0x80);
    prdt[0] = (u32)(d.bufPhys & 0xFFFFFFFF);
    prdt[1] = (u32)(d.bufPhys >> 32);
    prdt[2] = 0;
    prdt[3] = (bytes - 1) | (1u << 31);

    ct[0] = 0x27;
    ct[1] = 0x80;
    ct[2] = cmd;
    ct[3] = 0;
    ct[4] = lba & 0xFF; ct[5] = (lba >> 8) & 0xFF; ct[6] = (lba >> 16) & 0xFF;
    ct[7] = cmd == 0xEC ? 0 : 0x40;
    ct[8] = (lba >> 24) & 0xFF; ct[9] = (lba >> 32) & 0xFF; ct[10] = (lba >> 40) & 0xFF;
    ct[11] = 0;
    ct[12] = count & 0xFF; ct[13] = (count >> 8) & 0xFF;

    for (int i = 0; i < 1000000; ++i)
        if (!(*preg(d, 0x20) & (TFD_BSY | TFD_DRQ))) break;

    *preg(d, 0x38) = 1;

    for (int i = 0; i < 20000000; ++i) {
        if (!(*preg(d, 0x38) & 1)) break;
        if (*preg(d, 0x10) & (1u << 30)) return false;
    }
    if (*preg(d, 0x38) & 1) return false;
    if (*preg(d, 0x10) & (1u << 30)) return false;
    return true;
}

void identify(Port& d) {
    if (!issue(d, 0xEC, 0, 1, false)) return;
    const u16* w = reinterpret_cast<const u16*>(d.buf);
    u64 lba48 = (u64)w[100] | ((u64)w[101] << 16) | ((u64)w[102] << 32) | ((u64)w[103] << 48);
    u64 lba28 = (u64)w[60] | ((u64)w[61] << 16);
    d.sectors = (w[83] & (1u << 10)) && lba48 ? lba48 : lba28;

    int k = 0;
    for (int i = 27; i <= 46; ++i) { d.model[k++] = (char)(w[i] >> 8); d.model[k++] = (char)(w[i] & 0xFF); }
    d.model[k] = 0;
    while (k && d.model[k - 1] == ' ') d.model[--k] = 0;
    int s = 0; while (d.model[s] == ' ') ++s;
    if (s) memmove(d.model, d.model + s, (u64)(k - s + 1));
}

bool rw(int disk, u64 lba, void* buf, u32 count, bool write) {
    if (disk < 0 || disk >= g_ndisk) return false;
    Port& d = g_disk[disk];
    u8* p = static_cast<u8*>(buf);
    while (count) {
        u32 n = count > MAX_SECT ? MAX_SECT : count;
        if (write) memcpy(d.buf, p, n * 512);
        if (!issue(d, write ? 0x35 : 0x25, lba, n, write)) return false;
        if (!write) memcpy(p, d.buf, n * 512);
        lba += n; p += n * 512; count -= n;
    }
    return true;
}
}

void initController(const pci::Device& dev) {
    pci::enableBusMaster(dev);
    u64 abarPhys = pci::bar(dev, 5);
    if (!abarPhys) return;
    volatile u8* abar = reinterpret_cast<volatile u8*>(vmm::mapMmio(abarPhys, 0x2000));

    if (*reg(abar, 0x24) & 1) {
        *reg(abar, 0x28) |= (1u << 1);
        for (int i = 0; i < 2000000 && (*reg(abar, 0x28) & 1); ++i) asm volatile("pause");
    }
    *reg(abar, 0x04) |= (1u << 31);
    bool sss = *reg(abar, 0x00) & (1u << 27);

    u32 pi = *reg(abar, 0x0C);
    for (int p = 0; p < 32 && g_ndisk < MAX_DISKS; ++p) {
        if (!(pi & (1u << p))) continue;
        Port probe; probe.abar = abar; probe.port = p;

        if (sss && !(*preg(probe, 0x18) & 0x2)) {
            *preg(probe, 0x18) |= 0x2 | 0x4;
            for (int i = 0; i < 20000000 && (*preg(probe, 0x28) & 0xF) != 3; ++i) asm volatile("pause");
        }
        u32 ssts = *preg(probe, 0x28);
        // Желаю мучений
        if ((ssts & 0xF) != 3) continue;
        u32 ipm = (ssts >> 8) & 0xF;
        if (ipm != 1) {
            *preg(probe, 0x18) = (*preg(probe, 0x18) & 0x0FFFFFFFu) | (1u << 28);
            for (int i = 0; i < 2000000 && ((*preg(probe, 0x28) >> 8) & 0xF) != 1; ++i) asm volatile("pause");
        }
        if (*preg(probe, 0x24) != 0x00000101) continue;
        Port& d = g_disk[g_ndisk];
        d.abar = abar;
        d.port = p;
        if (!rebase(d)) continue;
        identify(d);
        if (!d.sectors) continue;
        ++g_ndisk;
    }
}

bool init() {
    pci::Device devs[4];
    int n = pci::findAll(0x01, 0x06, 0xFF, devs, 4);
    pci::Device raid[4];
    int nr = pci::findAll(0x01, 0x04, 0xFF, raid, 4);
    for (int i = 0; i < nr && n < 4; ++i) if (raid[i].vendor == 0x8086) devs[n++] = raid[i];
    for (int i = 0; i < n; ++i) initController(devs[i]);
    return g_ndisk > 0;
}

bool present() { return g_ndisk > 0; }
int  diskCount() { return g_ndisk; }
u64  diskSectors(int i) { return i >= 0 && i < g_ndisk ? g_disk[i].sectors : 0; }
const char* diskModel(int i) { return i >= 0 && i < g_ndisk ? g_disk[i].model : ""; }
bool diskRead(int i, u64 lba, void* buf, u32 count) { return rw(i, lba, buf, count, false); }
bool diskWrite(int i, u64 lba, const void* buf, u32 count) { return rw(i, lba, const_cast<void*>(buf), count, true); }

bool readSector(u32 lba, void* buf) { return rw(0, lba, buf, 1, false); }
bool writeSector(u32 lba, const void* buf) { return rw(0, lba, const_cast<void*>(buf), 1, true); }
}
