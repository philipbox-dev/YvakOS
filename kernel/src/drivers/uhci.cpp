// ЫвакОС - контроллер UHCI (USB 1.1). Компаньон EHCI на чипсетах Intel до 5-й серии:
// через него идут мыши, клавиатуры и всё, что работает на низкой и полной скорости.
// Расписание: каждый кадр (1 мс) контроллер проходит очереди опроса клавиатур и мышей,
// потом общую очередь, где по одной идут управляющие и объёмные передачи.
#include "usb2_hc.hpp"
#include "pci.hpp"
#include "../io.h"
#include "../mem/pmm.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"

namespace yvak::usb2 {
namespace {
using namespace yvak::io;

struct Td { u32 link, cs, token, buf; u32 sw[4]; };     // 32 байта
struct Qh { u32 link, elem; u32 pad[2]; };              // 16 байт

constexpr int MAX_UHCI = 8;
constexpr int TD_POOL = 300;                 // 16 КБ по 64 байта + установка и статус
constexpr u32 XFER_MAX = 16 * 1024;
constexpr u32 BOUNCE = XFER_MAX;

constexpr u16 R_CMD = 0x00, R_STS = 0x02, R_INTR = 0x04, R_FRNUM = 0x06, R_FLBASE = 0x08,
              R_SOF = 0x0C, R_PORT = 0x10;
constexpr u16 CMD_RUN = 1, CMD_HCRESET = 2, CMD_GRESET = 4, CMD_CF = 0x40, CMD_MAXP = 0x80;
constexpr u16 PS_CCS = 1, PS_CSC = 2, PS_PE = 4, PS_PEC = 8, PS_LS = 1u << 8, PS_RESET = 1u << 9;
constexpr u16 PS_W1C = PS_CSC | PS_PEC;
constexpr u16 PS_KEEP = PS_PE | (1u << 6) | PS_RESET | (1u << 12);   // запись не должна их сбить

constexpr u32 LINK_T = 1, LINK_QH = 2, LINK_VF = 4;
constexpr u32 CS_ACTIVE = 1u << 23, CS_STALL = 1u << 22, CS_DBUF = 1u << 21, CS_BABBLE = 1u << 20,
              CS_CRC = 1u << 18, CS_BITSTUFF = 1u << 17, CS_IOC = 1u << 24,
              CS_LS = 1u << 26, CS_ERR3 = 3u << 27, CS_SPD = 1u << 29;
constexpr u32 PID_IN = 0x69, PID_OUT = 0xE1, PID_SETUP = 0x2D;

struct Uhci {
    u16 io = 0;
    int nports = 0;
    u32* frames = nullptr; u32 framesPhys = 0;
    u8* misc = nullptr; u32 miscPhys = 0;      // очереди, TD опроса, буферы опроса, установка
    Td* td = nullptr; u32 tdPhys = 0;
    u8* bounce = nullptr; u32 bouncePhys = 0;
    Pipe intr[MAX_INTR];
    u16 intrLen[MAX_INTR] = {};
    bool intrOn[MAX_INTR] = {};
};
Uhci g_u[MAX_UHCI];

// Раскладка страницы misc.
constexpr u32 M_INTR_QH = 0, M_ASYNC_QH = 16 * MAX_INTR, M_INTR_TD = 256, M_INTR_BUF = 1024,
              M_SETUP = 2048;
static_assert(M_INTR_TD + 32 * MAX_INTR <= M_INTR_BUF && M_INTR_BUF + 64 * MAX_INTR <= M_SETUP);

Qh& intrQh(Uhci& u, int i) { return *reinterpret_cast<Qh*>(u.misc + M_INTR_QH + 16 * i); }
u32 intrQhPhys(Uhci& u, int i) { return u.miscPhys + M_INTR_QH + 16 * (u32)i; }
Qh& asyncQh(Uhci& u) { return *reinterpret_cast<Qh*>(u.misc + M_ASYNC_QH); }
u32 asyncQhPhys(Uhci& u) { return u.miscPhys + M_ASYNC_QH; }
Td& intrTd(Uhci& u, int i) { return *reinterpret_cast<Td*>(u.misc + M_INTR_TD + 32 * i); }
u32 intrTdPhys(Uhci& u, int i) { return u.miscPhys + M_INTR_TD + 32 * (u32)i; }
u8* intrBuf(Uhci& u, int i) { return u.misc + M_INTR_BUF + 64 * i; }
u32 intrBufPhys(Uhci& u, int i) { return u.miscPhys + M_INTR_BUF + 64 * (u32)i; }
u32 tdPhys(Uhci& u, int i) { return u.tdPhys + 32 * (u32)i; }

inline void mb() { asm volatile("mfence" ::: "memory"); }

void* dmaPages(u32 n, u32& phys) {
    u64 p = n == 1 ? pmm::allocBelow(0x100000000ull) : pmm::allocContiguousBelow(n, 0x100000000ull);
    if (!p) return nullptr;
    phys = (u32)p;
    void* v = pmm::phys2virt(p);
    memset(v, 0, n * 4096);
    return v;
}

u32 token(u32 pid, const Pipe& p, bool toggle, u32 len) {
    u32 ml = len ? len - 1 : 0x7FF;
    return pid | ((u32)p.addr << 8) | ((u32)(p.ep & 0xF) << 15) | (toggle ? 1u << 19 : 0) | (ml << 21);
}
u32 csFor(const Pipe& p) { return CS_ACTIVE | CS_ERR3 | (p.speed == SPEED_LOW ? CS_LS : 0); }
u32 actual(u32 cs) { return ((cs & 0x7FF) + 1) & 0x7FF; }
u32 maxLen(u32 tok) { return ((tok >> 21) + 1) & 0x7FF; }

bool initOne(Uhci& u, const pci::Device& d) {
    u32 bar4 = pci::read32(d.bus, d.slot, d.func, 0x20);
    if (!(bar4 & 1)) return false;
    u.io = (u16)(bar4 & ~3u);
    u32 cmd = pci::read32(d.bus, d.slot, d.func, 0x04);
    pci::write32(d.bus, d.slot, d.func, 0x04, (cmd & 0xFFFF) | 0x5);   // порты ввода-вывода и DMA
    // LEGSUP: SMI от USB выключены, BIOS больше не изображает через нас клавиатуру PS/2.
    u32 leg = pci::read32(d.bus, d.slot, d.func, 0xC0);
    pci::write32(d.bus, d.slot, d.func, 0xC0, (leg & 0xFFFF0000u) | 0x8F00);

    outw(u.io + R_CMD, CMD_GRESET);
    sleepMs(50);
    outw(u.io + R_CMD, 0);
    sleepMs(10);
    outw(u.io + R_CMD, CMD_HCRESET);
    u64 end = nowMs() + 50;
    while ((inw(u.io + R_CMD) & CMD_HCRESET) && nowMs() < end) sleepMs(1);
    if (inw(u.io + R_CMD) & CMD_HCRESET) return false;

    u.frames = static_cast<u32*>(dmaPages(1, u.framesPhys));
    u.misc = static_cast<u8*>(dmaPages(1, u.miscPhys));
    u.td = static_cast<Td*>(dmaPages((TD_POOL * 32 + 4095) / 4096, u.tdPhys));
    u.bounce = static_cast<u8*>(dmaPages(BOUNCE / 4096, u.bouncePhys));
    if (!u.frames || !u.misc || !u.td || !u.bounce) { klog::f("uhci: нет памяти ниже 4 ГиБ\n"); return false; }

    for (int i = 0; i < MAX_INTR; ++i) {
        intrQh(u, i).link = (i + 1 < MAX_INTR ? intrQhPhys(u, i + 1) : asyncQhPhys(u)) | LINK_QH;
        intrQh(u, i).elem = LINK_T;
    }
    asyncQh(u).link = LINK_T;
    asyncQh(u).elem = LINK_T;
    for (int i = 0; i < 1024; ++i) u.frames[i] = intrQhPhys(u, 0) | LINK_QH;
    mb();

    outw(u.io + R_INTR, 0);
    outw(u.io + R_FRNUM, 0);
    outl(u.io + R_FLBASE, u.framesPhys);
    outb(u.io + R_SOF, 0x40);
    outw(u.io + R_STS, 0xFFFF);
    outw(u.io + R_CMD, CMD_MAXP | CMD_CF | CMD_RUN);

    // Портов обычно два; у настоящего порта бит 7 всегда читается единицей.
    u.nports = 0;
    for (int p = 0; p < 8; ++p) {
        u16 v = inw(u.io + R_PORT + 2 * p);
        if (v == 0xFFFF || !(v & 0x80)) break;
        ++u.nports;
    }
    if (u.nports == 0) u.nports = 2;
    return true;
}

// Ждём цепочку TD first..last-1. dataFirst..dataLast - стадия данных. Короткий пакет
// на приёме: у объёмной передачи это конец, у управляющей - переход к статусу.
int waitChain(Uhci& u, int first, int last, int dataFirst, int dataLast, int statusTd,
              bool in, u32 timeoutMs, int& doneData) {
    u64 end = nowMs() + timeoutMs;
    u32 spins = 0;
    bool jumped = false;
    for (;;) {
        int bytes = 0;
        bool pending = false, shortIn = false;
        doneData = 0;
        for (int i = first; i < last; ++i) {
            u32 cs = u.td[i].cs;
            if (cs & CS_ACTIVE) { pending = true; break; }
            if (cs & CS_STALL) return X_STALL;
            if (cs & (CS_DBUF | CS_BABBLE | CS_CRC | CS_BITSTUFF)) return X_ERR;
            if (i < dataFirst || i > dataLast) continue;
            u32 got = actual(cs);
            bytes += (int)got;
            ++doneData;
            if (in && got < maxLen(u.td[i].token)) { shortIn = true; break; }
        }
        if (!pending) return bytes;
        if (shortIn) {
            if (statusTd < 0) return bytes;
            if (!jumped) {   // очередь стоит на коротком TD: ведём её сразу к статусу
                asyncQh(u).elem = tdPhys(u, statusTd);
                mb();
                jumped = true;
            }
            if (!(u.td[statusTd].cs & CS_ACTIVE)) {
                if (u.td[statusTd].cs & CS_STALL) return X_STALL;
                return bytes;
            }
        }
        if (nowMs() > end) return X_TIMEOUT;
        waitStep(spins);
    }
}

// Снять очередь и погасить TD: контроллер мог как раз держать один из них.
void stopAsync(Uhci& u, int n) {
    asyncQh(u).elem = LINK_T;
    mb();
    for (int i = 0; i < n; ++i) u.td[i].cs &= ~CS_ACTIVE;
    sleepMs(2);
}

// --- Операции ---

int opPorts(void* c) { return static_cast<Uhci*>(c)->nports; }

int opPortStatus(void* c, int p) {
    Uhci& u = *static_cast<Uhci*>(c);
    u16 off = (u16)(u.io + R_PORT + 2 * p);
    u16 v = inw(off);
    int r = (v & PS_CCS) ? 1 : 0;
    if (v & PS_CSC) r |= 2;
    if (v & PS_W1C) outw(off, (u16)((v & PS_KEEP) | (v & PS_W1C)));
    return r;
}

int opPortReset(void* c, int p) {
    Uhci& u = *static_cast<Uhci*>(c);
    u16 off = (u16)(u.io + R_PORT + 2 * p);
    u16 v = inw(off);
    if (!(v & PS_CCS)) return -1;
    outw(off, (u16)((v & PS_KEEP & ~PS_PE) | PS_RESET));
    sleepMs(50);
    outw(off, (u16)(inw(off) & PS_KEEP & ~PS_RESET));
    sleepMs(1);
    for (int t = 0; t < 10; ++t) {
        v = inw(off);
        if (!(v & PS_CCS)) return -1;
        if (v & PS_W1C) { outw(off, (u16)((v & PS_W1C) | PS_PE)); continue; }
        if (v & PS_PE) break;
        outw(off, (u16)(v & PS_KEEP) | PS_PE);
        sleepMs(10);
    }
    v = inw(off);
    if (!(v & PS_PE)) return -1;
    return (v & PS_LS) ? SPEED_LOW : SPEED_FULL;
}

int opControl(void* c, Pipe& p, const Setup& s, void* data) {
    Uhci& u = *static_cast<Uhci*>(c);
    u32 mps = p.mps ? p.mps : 8;
    if (s.len > 1024 || (s.len + mps - 1) / mps + 2 > TD_POOL) return X_ERR;
    bool in = s.rt & 0x80;
    memcpy(u.misc + M_SETUP, &s, 8);
    if (!in && s.len && data) memcpy(u.bounce, data, s.len);
    int n = 0;
    u32 base = csFor(p);
    u.td[n].cs = base;
    u.td[n].token = token(PID_SETUP, p, false, 8);
    u.td[n].buf = u.miscPhys + M_SETUP;
    ++n;
    int dataFirst = n;
    bool tog = true;
    for (u32 off = 0; off < s.len; off += mps) {
        u32 chunk = s.len - off > mps ? mps : s.len - off;
        u.td[n].cs = base | (in ? CS_SPD : 0);
        u.td[n].token = token(in ? PID_IN : PID_OUT, p, tog, chunk);
        u.td[n].buf = u.bouncePhys + off;
        tog = !tog; ++n;
    }
    int dataLast = n - 1;
    int status = n;
    u.td[n].cs = base | CS_IOC;
    u.td[n].token = token((in && s.len) ? PID_OUT : PID_IN, p, true, 0);
    u.td[n].buf = 0;
    ++n;
    for (int i = 0; i < n; ++i) u.td[i].link = i + 1 < n ? (tdPhys(u, i + 1) | LINK_VF) : LINK_T;
    mb();
    asyncQh(u).elem = tdPhys(u, 0);
    mb();
    int done = 0;
    int r = waitChain(u, 0, n, dataFirst, dataLast, status, in, 1000, done);
    stopAsync(u, n);
    if (r > 0 && in && data) memcpy(data, u.bounce, (u32)r);
    return r;
}

int opBulk(void* c, Pipe& p, void* data, u32 len) {
    Uhci& u = *static_cast<Uhci*>(c);
    u32 mps = p.mps ? p.mps : 64;
    if (len > XFER_MAX || !len || (len + mps - 1) / mps > TD_POOL) return X_ERR;
    if (!p.in) memcpy(u.bounce, data, len);
    u32 base = csFor(p) | (p.in ? CS_SPD : 0);
    int n = 0;
    bool tog = p.toggle;
    for (u32 off = 0; off < len; off += mps) {
        u32 chunk = len - off > mps ? mps : len - off;
        u.td[n].cs = base;
        u.td[n].token = token(p.in ? PID_IN : PID_OUT, p, tog, chunk);
        u.td[n].buf = u.bouncePhys + off;
        tog = !tog; ++n;
    }
    u.td[n - 1].cs |= CS_IOC;
    for (int i = 0; i < n; ++i) u.td[i].link = i + 1 < n ? (tdPhys(u, i + 1) | LINK_VF) : LINK_T;
    mb();
    asyncQh(u).elem = tdPhys(u, 0);
    mb();
    int done = 0;
    int r = waitChain(u, 0, n, 0, n - 1, -1, p.in, 5000, done);
    stopAsync(u, n);
    // Чередование DATA0/1: каждый принятый пакет его переключает, STALL - сброс в 0.
    if (r >= 0) { if (done & 1) p.toggle ^= 1; }
    if (r > 0 && p.in) memcpy(data, u.bounce, (u32)r);
    return r;
}

void armIntr(Uhci& u, int slot) {
    Pipe& p = u.intr[slot];
    Td& t = intrTd(u, slot);
    t.link = LINK_T;
    t.buf = intrBufPhys(u, slot);
    t.token = token(PID_IN, p, p.toggle, u.intrLen[slot]);
    mb();
    t.cs = csFor(p) | CS_SPD;
    mb();
    intrQh(u, slot).elem = intrTdPhys(u, slot);
    mb();
}

bool opIntrOpen(void* c, int slot, Pipe& p, u16 len) {
    Uhci& u = *static_cast<Uhci*>(c);
    if (slot < 0 || slot >= MAX_INTR) return false;
    u.intr[slot] = p;
    u.intrLen[slot] = len > 64 ? 64 : (len ? len : 8);
    u.intrOn[slot] = true;
    armIntr(u, slot);
    return true;
}

int opIntrPoll(void* c, int slot, u8* out) {
    Uhci& u = *static_cast<Uhci*>(c);
    if (slot < 0 || slot >= MAX_INTR || !u.intrOn[slot]) return X_ERR;
    u32 cs = intrTd(u, slot).cs;
    if (cs & CS_ACTIVE) return 0;
    if (cs & (CS_STALL | CS_DBUF | CS_BABBLE | CS_CRC | CS_BITSTUFF)) {
        armIntr(u, slot);
        return X_ERR;
    }
    u32 got = actual(cs);
    if (got > u.intrLen[slot]) got = u.intrLen[slot];
    memcpy(out, intrBuf(u, slot), got);
    u.intr[slot].toggle ^= 1;
    armIntr(u, slot);
    return (int)got;
}

void opIntrClose(void* c, int slot) {
    Uhci& u = *static_cast<Uhci*>(c);
    if (slot < 0 || slot >= MAX_INTR) return;
    u.intrOn[slot] = false;
    intrQh(u, slot).elem = LINK_T;
    mb();
    intrTd(u, slot).cs = 0;
}

void opPipeClose(void*, Pipe& p) { p.hcData = -1; }

const HcOps OPS = { "UHCI", opPorts, opPortStatus, opPortReset, opControl, opBulk,
                    opIntrOpen, opIntrPoll, opIntrClose, opPipeClose, nullptr, XFER_MAX };
}

int uhciInit(Hc* out, int max) {
    pci::Device devs[MAX_UHCI];
    int n = pci::findAll(0x0C, 0x03, 0x00, devs, MAX_UHCI);
    int got = 0;
    for (int i = 0; i < n && got < max; ++i) {
        Uhci& u = g_u[got];
        if (!initOne(u, devs[i])) {
            klog::f("uhci: %04x:%04x не завёлся\n", devs[i].vendor, devs[i].device);
            continue;
        }
        klog::f("uhci: %04x:%04x на %02x:%02x.%d, порты 0x%x, портов %d\n", devs[i].vendor, devs[i].device,
                devs[i].bus, devs[i].slot, devs[i].func, (unsigned)u.io, u.nports);
        out[got].ops = &OPS; out[got].ctx = &u; out[got].high = false;
        out[got].vendor = devs[i].vendor; out[got].device = devs[i].device;
        out[got].bus = devs[i].bus; out[got].slot = devs[i].slot; out[got].func = devs[i].func;
        ++got;
    }
    return got;
}
}
