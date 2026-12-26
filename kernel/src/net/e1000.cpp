// ЫвакОС - Ethernet Intel: 8254x (e1000), 82574 (e1000e), 82579 и I217/I218/I219.

#include "internal.hpp"
#include "../drivers/pci.hpp"
#include "../mem/pmm.hpp"
#include "../mem/vmm.hpp"
#include "../cpu/pit.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"

namespace yvak::net {
namespace {
constexpr u32 CTRL = 0x0000, STATUS = 0x0008, EERD = 0x0014, CTRL_EXT = 0x0018, MDIC = 0x0020;
constexpr u32 EXTCNF_CTRL = 0x0F00, IMC = 0x00D8, ICR = 0x00C0;
constexpr u32 RCTL = 0x0100, TCTL = 0x0400, TIPG = 0x0410;
constexpr u32 RDBAL = 0x2800, RDBAH = 0x2804, RDLEN = 0x2808, RDH = 0x2810, RDT = 0x2818;
constexpr u32 TDBAL = 0x3800, TDBAH = 0x3804, TDLEN = 0x3808, TDH = 0x3810, TDT = 0x3818;
constexpr u32 MTA = 0x5200, RAL0 = 0x5400, RAH0 = 0x5404;

constexpr int NRX = 128, NTX = 64, BUF = 2048;

struct RxDesc { u64 addr; u16 len; u16 csum; u8 status; u8 errors; u16 special; } __attribute__((packed));
struct TxDesc { u64 addr; u16 len; u8 cso; u8 cmd; u8 status; u8 css; u16 special; } __attribute__((packed));

struct Model { u16 id; const char* name; bool pch; };
const Model MODELS[] = {
    { 0x100E, "Intel 82540EM", false }, { 0x100F, "Intel 82545EM", false }, { 0x1004, "Intel 82543GC", false },
    { 0x1015, "Intel 82540EM", false }, { 0x1017, "Intel 82540EP", false }, { 0x1019, "Intel 82547EI", false },
    { 0x101E, "Intel 82540EP", false }, { 0x1026, "Intel 82545GM", false }, { 0x1076, "Intel 82541GI", false },
    { 0x107C, "Intel 82541PI", false }, { 0x10B9, "Intel 82572EI", false }, { 0x105E, "Intel 82571EB", false },
    { 0x10D3, "Intel 82574L", false },  { 0x10F6, "Intel 82574L", false },  { 0x150C, "Intel 82583V", false },
    { 0x1502, "Intel 82579LM", true },  { 0x1503, "Intel 82579V", true },
    { 0x153A, "Intel I217-LM", true },  { 0x153B, "Intel I217-V", true },
    { 0x155A, "Intel I218-LM", true },  { 0x1559, "Intel I218-V", true },  { 0x15A0, "Intel I218-LM", true },
    { 0x15A1, "Intel I218-V", true },   { 0x15A2, "Intel I218-LM", true }, { 0x15A3, "Intel I218-V", true },
    { 0x156F, "Intel I219-LM", true },  { 0x1570, "Intel I219-V", true },  { 0x15B7, "Intel I219-LM", true },
    { 0x15B8, "Intel I219-V", true },   { 0x15B9, "Intel I219-LM", true }, { 0x15D7, "Intel I219-LM", true },
    { 0x15D8, "Intel I219-V", true },   { 0x15E3, "Intel I219-LM", true }, { 0x15D6, "Intel I219-V", true },
    { 0x15BB, "Intel I219-LM", true },  { 0x15BC, "Intel I219-V", true },  { 0x15BD, "Intel I219-LM", true },
    { 0x15BE, "Intel I219-V", true },   { 0x0D4E, "Intel I219-LM", true }, { 0x0D4F, "Intel I219-V", true },
    { 0x0D4C, "Intel I219-LM", true },  { 0x0D4D, "Intel I219-V", true },
};

struct Nic {
    Netif nif;
    volatile u8* mmio = nullptr;
    bool pch = false;
    RxDesc* rx = nullptr; u64 rxPhys = 0; u8* rxBuf = nullptr; u64 rxBufPhys = 0; int rxNext = 0;
    TxDesc* tx = nullptr; u64 txPhys = 0; u8* txBuf = nullptr; u64 txBufPhys = 0; int txTail = 0;
};
Nic g_nic[2];
int g_nnic = 0;

inline u32 rd(Nic& n, u32 r) { return *reinterpret_cast<volatile u32*>(n.mmio + r); }
inline void wr(Nic& n, u32 r, u32 v) { *reinterpret_cast<volatile u32*>(n.mmio + r) = v; }

void spinMs(u32 ms) {
    u64 hz = pit::hz() ? pit::hz() : 1000, t0 = pit::ticks();
    while ((pit::ticks() - t0) * 1000 / hz < ms) asm volatile("pause");
}

bool phyLock(Nic& n) {
    if (!n.pch) return true;
    for (int i = 0; i < 100; ++i) {
        wr(n, EXTCNF_CTRL, rd(n, EXTCNF_CTRL) | (1u << 5));
        if (rd(n, EXTCNF_CTRL) & (1u << 5)) return true;
        spinMs(1);
    }
    return false;
}
void phyUnlock(Nic& n) { if (n.pch) wr(n, EXTCNF_CTRL, rd(n, EXTCNF_CTRL) & ~(1u << 5)); }

int phyAddr(Nic& n) { return n.pch ? 2 : 1; }

bool mdio(Nic& n, bool write, int reg, u16& val) {
    u32 cmd = ((u32)reg << 16) | ((u32)phyAddr(n) << 21) | ((write ? 1u : 2u) << 26) | (write ? val : 0);
    wr(n, MDIC, cmd);
    for (int i = 0; i < 2000; ++i) {
        u32 v = rd(n, MDIC);
        if (v & (1u << 28)) {
            if (v & (1u << 30)) return false;
            if (!write) val = (u16)v;
            return true;
        }
        for (int k = 0; k < 50; ++k) asm volatile("pause");
    }
    return false;
}

bool readMac(Nic& n) {
    u32 lo = rd(n, RAL0), hi = rd(n, RAH0);
    if ((hi & (1u << 31)) && (lo || (hi & 0xFFFF))) {
        for (int i = 0; i < 4; ++i) n.nif.mac[i] = (u8)(lo >> (8 * i));
        n.nif.mac[4] = (u8)hi; n.nif.mac[5] = (u8)(hi >> 8);
        return true;
    }
    if (n.pch) return false;

    for (int w = 0; w < 3; ++w) {
        wr(n, EERD, 1u | ((u32)w << 8));
        u32 v = 0;
        for (int i = 0; i < 10000; ++i) { v = rd(n, EERD); if (v & (1u << 4)) break; }
        if (!(v & (1u << 4))) return false;
        n.nif.mac[w * 2] = (u8)(v >> 16); n.nif.mac[w * 2 + 1] = (u8)(v >> 24);
    }
    return true;
}

bool nicSend(Netif* nif, const u8* f, int len) {
    Nic& n = *static_cast<Nic*>(nif->drv);
    if (len > BUF) return false;
    TxDesc& d = n.tx[n.txTail];

    if (d.cmd && !(d.status & 1)) {
        for (int i = 0; i < 100000 && !(((volatile TxDesc&)d).status & 1); ++i) asm volatile("pause");
        if (!(((volatile TxDesc&)d).status & 1)) return false;
    }
    memcpy(n.txBuf + n.txTail * BUF, f, (usize)len);
    d.addr = n.txBufPhys + (u64)n.txTail * BUF;
    d.len = (u16)len;
    d.cso = 0; d.css = 0; d.special = 0;
    d.status = 0;
    d.cmd = 0x01 | 0x02 | 0x08;
    asm volatile("" ::: "memory");
    n.txTail = (n.txTail + 1) % NTX;
    wr(n, TDT, (u32)n.txTail);
    return true;
}

int nicPoll(Netif* nif, u8* buf, int cap) {
    Nic& n = *static_cast<Nic*>(nif->drv);
    for (int guard = 0; guard < NRX; ++guard) {
        volatile RxDesc& d = n.rx[n.rxNext];
        if (!(d.status & 1)) return 0;
        int len = d.len;
        bool good = (d.status & 2) && !(d.errors & 0x97) && len > 0 && len <= cap;
        if (good) memcpy(buf, n.rxBuf + n.rxNext * BUF, (usize)len);
        else nif->rxDrops++;
        d.status = 0;
        int done = n.rxNext;
        n.rxNext = (n.rxNext + 1) % NRX;
        wr(n, RDT, (u32)done);
        if (good) return len;
    }
    return 0;
}

void nicTick(Netif* nif) {
    Nic& n = *static_cast<Nic*>(nif->drv);
    nif->link = (rd(n, STATUS) & 2) != 0;
}

bool bringUp(Nic& n, const pci::Device& dev, const Model& m) {
    pci::enableBusMaster(dev);
    u64 bar = pci::bar(dev, 0);
    if (!bar) return false;
    n.mmio = static_cast<volatile u8*>(vmm::mapMmio(bar, 0x20000));
    if (!n.mmio) return false;
    n.pch = m.pch;

    wr(n, IMC, 0xFFFFFFFFu);
    wr(n, RCTL, 0);
    wr(n, TCTL, 0);
    spinMs(10);
    if (!n.pch) {
        wr(n, CTRL, rd(n, CTRL) | (1u << 26));
        spinMs(20);
        for (int i = 0; i < 1000 && (rd(n, CTRL) & (1u << 26)); ++i) spinMs(1);
        wr(n, IMC, 0xFFFFFFFFu);
    }
    (void)rd(n, ICR);

    if (!readMac(n)) { klog::f("e1000: %s - не прочитался MAC\n", m.name); return false; }

    u32 ctrl = rd(n, CTRL);
    ctrl |= (1u << 6) | (1u << 5);
    ctrl &= ~((1u << 3) | (1u << 31) | (1u << 7));
    wr(n, CTRL, ctrl);

    if (phyLock(n)) {
        u16 bmcr = 0;
        if (mdio(n, false, 0, bmcr)) {
            if (bmcr & (1u << 11)) {
                bmcr = (u16)((bmcr & ~(1u << 11)) | (1u << 12) | (1u << 9));
                mdio(n, true, 0, bmcr);
                klog::f("e1000: PHY был выключен - включил\n");
            }
        } else klog::f("e1000: PHY не ответил по MDIO (не страшно, если линия поднимется)\n");
        phyUnlock(n);
    }

    for (int i = 0; i < 128; ++i) wr(n, MTA + i * 4, 0);

    n.rxPhys = pmm::alloc(); n.txPhys = pmm::alloc();
    n.rxBufPhys = pmm::allocContiguous(NRX * BUF / 4096);
    n.txBufPhys = pmm::allocContiguous(NTX * BUF / 4096);
    if (!n.rxPhys || !n.txPhys || !n.rxBufPhys || !n.txBufPhys) return false;
    n.rx = static_cast<RxDesc*>(pmm::phys2virt(n.rxPhys));
    n.tx = static_cast<TxDesc*>(pmm::phys2virt(n.txPhys));
    n.rxBuf = static_cast<u8*>(pmm::phys2virt(n.rxBufPhys));
    n.txBuf = static_cast<u8*>(pmm::phys2virt(n.txBufPhys));
    memset(n.rx, 0, 4096); memset(n.tx, 0, 4096);
    for (int i = 0; i < NRX; ++i) n.rx[i].addr = n.rxBufPhys + (u64)i * BUF;

    wr(n, RDBAL, (u32)n.rxPhys); wr(n, RDBAH, (u32)(n.rxPhys >> 32));
    wr(n, RDLEN, NRX * sizeof(RxDesc));
    wr(n, RDH, 0); wr(n, RDT, NRX - 1);
    n.rxNext = 0;
    wr(n, TDBAL, (u32)n.txPhys); wr(n, TDBAH, (u32)(n.txPhys >> 32));
    wr(n, TDLEN, NTX * sizeof(TxDesc));
    wr(n, TDH, 0); wr(n, TDT, 0);
    n.txTail = 0;

    wr(n, RCTL, (1u << 1) | (1u << 15) | (1u << 26));

    wr(n, TIPG, 0x0060200A);
    wr(n, TCTL, (1u << 1) | (1u << 3) | (0x0Fu << 4) | (0x3Fu << 12) | (1u << 24));

    Netif& f = n.nif;
    f = Netif{};
    readMac(n);
    int k = 0; for (; m.name[k] && k < 63; ++k) f.desc[k] = m.name[k]; f.desc[k] = 0;
    f.kind = 0;
    f.drv = &n;
    f.send = nicSend;
    f.poll = nicPoll;
    f.tick = nicTick;
    f.link = (rd(n, STATUS) & 2) != 0;
    klog::f("e1000: %s на %02x:%02x.%x, MMIO %p, линия %s\n", m.name, dev.bus, dev.slot, dev.func, (void*)bar, f.link ? "есть" : "нет");
    return true;
}
}

void e1000Probe() {
    pci::Device devs[8];
    int n = pci::findAll(0x02, 0x00, 0xFF, devs, 8);
    for (int i = 0; i < n && g_nnic < 2; ++i) {
        if (devs[i].vendor != 0x8086) continue;
        const Model* m = nullptr;
        for (const Model& x : MODELS) if (x.id == devs[i].device) m = &x;
        if (!m) { klog::f("net: сетевая Intel %04x не знакома - пропускаю\n", devs[i].device); continue; }
        Nic& nic = g_nic[g_nnic];
        if (bringUp(nic, devs[i], *m)) { ++g_nnic; addIf(&nic.nif); }
    }
}
}
