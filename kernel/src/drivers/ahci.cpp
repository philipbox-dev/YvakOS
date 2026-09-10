// ЫвакОС - реализация AHCI (LBA48 READ/WRITE DMA EXT, слот команды 0).
#include "ahci.hpp"
#include "pci.hpp"
#include "../mem/pmm.hpp"
#include "../mem/vmm.hpp"
#include "../lib/string.h"

namespace yvak::ahci {

using namespace yvak;

namespace {

// Биты port->cmd.
constexpr u32 PXCMD_ST = 0x0001, PXCMD_FRE = 0x0010, PXCMD_FR = 0x4000, PXCMD_CR = 0x8000;
// Биты port->tfd.
constexpr u32 TFD_BSY = 0x80, TFD_DRQ = 0x08;

volatile u8* g_abar = nullptr;
int  g_port = -1;
bool g_present = false;
u64  g_clbPhys = 0, g_fbPhys = 0, g_ctPhys = 0;
u64  g_bouncePhys = 0;
void* g_bounce = nullptr;

inline volatile u32* reg(u64 off)              { return reinterpret_cast<volatile u32*>(g_abar + off); }
inline volatile u32* preg(int p, u64 off)      { return reinterpret_cast<volatile u32*>(g_abar + 0x100 + p * 0x80 + off); }

void portStop(int p) {
    *preg(p, 0x18) &= ~(PXCMD_ST | PXCMD_FRE);
    for (int i = 0; i < 1000000; ++i)
        if (!(*preg(p, 0x18) & (PXCMD_FR | PXCMD_CR))) break;
}
void portStart(int p) {
    for (int i = 0; i < 1000000; ++i)
        if (!(*preg(p, 0x18) & PXCMD_CR)) break;
    *preg(p, 0x18) |= PXCMD_FRE;
    *preg(p, 0x18) |= PXCMD_ST;
}

void rebase(int p) {
    portStop(p);
    g_clbPhys = pmm::alloc(); memset(pmm::phys2virt(g_clbPhys), 0, 4096);
    g_fbPhys  = pmm::alloc(); memset(pmm::phys2virt(g_fbPhys), 0, 4096);
    g_ctPhys  = pmm::alloc(); memset(pmm::phys2virt(g_ctPhys), 0, 4096);

    *preg(p, 0x00) = (u32)(g_clbPhys & 0xFFFFFFFF);   // CLB
    *preg(p, 0x04) = (u32)(g_clbPhys >> 32);          // CLBU
    *preg(p, 0x08) = (u32)(g_fbPhys & 0xFFFFFFFF);    // FB
    *preg(p, 0x0C) = (u32)(g_fbPhys >> 32);           // FBU

    // Команд. заголовок 0 -> таблица команд (dw2/dw3).
    u32* clb = reinterpret_cast<u32*>(pmm::phys2virt(g_clbPhys));
    clb[2] = (u32)(g_ctPhys & 0xFFFFFFFF);
    clb[3] = (u32)(g_ctPhys >> 32);

    *preg(p, 0x10) = 0xFFFFFFFF;   // очистить IS
    *preg(p, 0x30) = 0xFFFFFFFF;   // очистить SERR
    portStart(p);
}

bool issue(u32 lba, bool write) {
    int p = g_port;
    *preg(p, 0x10) = 0xFFFFFFFF;   // IS

    u32* clb = reinterpret_cast<u32*>(pmm::phys2virt(g_clbPhys));
    u32 dw0 = 5;                   // длина CFIS в dword (FIS_H2D = 20 байт)
    if (write) dw0 |= (1 << 6);    // бит W
    dw0 |= (1u << 16);             // PRDTL = 1
    clb[0] = dw0;
    clb[1] = 0;                    // PRDBC

    u8* ct = reinterpret_cast<u8*>(pmm::phys2virt(g_ctPhys));
    memset(ct, 0, 256);

    u32* prdt = reinterpret_cast<u32*>(ct + 0x80);
    prdt[0] = (u32)(g_bouncePhys & 0xFFFFFFFF);
    prdt[1] = (u32)(g_bouncePhys >> 32);
    prdt[2] = 0;
    prdt[3] = (512 - 1) | (1u << 31);   // DBC=511, I=1

    // FIS_REG_H2D.
    ct[0] = 0x27;                  // тип
    ct[1] = 0x80;                  // C=1 (команда)
    ct[2] = write ? 0x35 : 0x25;   // WRITE/READ DMA EXT
    ct[3] = 0;
    ct[4] = lba & 0xFF; ct[5] = (lba >> 8) & 0xFF; ct[6] = (lba >> 16) & 0xFF;
    ct[7] = 0x40;                  // device: LBA
    ct[8] = (lba >> 24) & 0xFF; ct[9] = 0; ct[10] = 0;
    ct[11] = 0;
    ct[12] = 1; ct[13] = 0;        // count = 1 сектор

    for (int i = 0; i < 1000000; ++i)
        if (!(*preg(p, 0x20) & (TFD_BSY | TFD_DRQ))) break;

    *preg(p, 0x38) = 1;            // CI: слот 0

    for (int i = 0; i < 5000000; ++i) {
        if (!(*preg(p, 0x38) & 1)) break;
        if (*preg(p, 0x10) & (1u << 30)) return false;   // TFES
    }
    if (*preg(p, 0x38) & 1) return false;                 // таймаут
    if (*preg(p, 0x10) & (1u << 30)) return false;
    return true;
}

} // namespace

bool init() {
    pci::Device d = pci::find(0x01, 0x06);   // mass storage / SATA
    if (!d.valid) return false;
    pci::enableBusMaster(d);
    u64 abar = pci::bar(d, 5);
    if (!abar) return false;
    g_abar = reinterpret_cast<volatile u8*>(vmm::mapMmio(abar, 0x2000));

    *reg(0x04) |= (1u << 31);                 // GHC.AE - режим AHCI

    u32 pi = *reg(0x0C);
    for (int p = 0; p < 32; ++p) {
        if (!(pi & (1u << p))) continue;
        u32 ssts = *preg(p, 0x28);
        if ((ssts & 0xF) != 3 || ((ssts >> 8) & 0xF) != 1) continue;  // нет активного устройства
        if (*preg(p, 0x24) != 0x00000101) continue;                   // только SATA-диск
        g_port = p;
        rebase(p);
        g_bouncePhys = pmm::alloc();
        g_bounce = pmm::phys2virt(g_bouncePhys);
        g_present = true;
        return true;
    }
    return false;
}

bool present() { return g_present; }

bool readSector(u32 lba, void* buf) {
    if (!g_present) return false;
    if (!issue(lba, false)) return false;
    memcpy(buf, g_bounce, 512);
    return true;
}
bool writeSector(u32 lba, const void* buf) {
    if (!g_present) return false;
    memcpy(g_bounce, buf, 512);
    return issue(lba, true);
}

} // namespace yvak::ahci
