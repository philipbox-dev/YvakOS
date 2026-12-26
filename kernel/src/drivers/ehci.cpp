// ЫвакОС - контроллер EHCI (USB 2.0). Ведёт только устройства высокой скорости:
// флешки, диски. Мыши и клавиатуры (низкая и полная скорость) отдаются компаньону UHCI,
// как и положено на чипсетах Intel до 5-й серии (ICH9 в Dell Precision M6400 и т.п.).
// Очередь асинхронная: у каждой точки свой QH в кольце, передачи идут по одной.
#include "usb2_hc.hpp"
#include "pci.hpp"
#include "../mem/pmm.hpp"
#include "../mem/vmm.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"

namespace yvak::usb2 {
u32 g_softRetries = 0;
namespace {

// Раскладка по спецификации EHCI 1.0, раздел 3.5 и 3.6 (поля 64-битных адресов тоже есть).
struct Qtd { u32 next, alt, token, buf[5], bufHi[5]; };
struct Qh  { u32 horiz, epChar, epCap, cur; u32 next, alt, token, buf[5], bufHi[5]; };

constexpr int MAX_EHCI = 4;
constexpr int QH_POOL = 32, QH_STRIDE = 128;     // одна страница
constexpr int TD_POOL = 63, TD_STRIDE = 64;      // последняя ячейка - пустышка
constexpr int TD_DUMMY = TD_POOL;
constexpr u32 BOUNCE = 64 * 1024;
constexpr u32 TD_BYTES = 16 * 1024;              // на один qTD (4 страницы из 5 возможных)
constexpr u32 XFER_MAX = 32 * 1024;
constexpr int SOFT_RETRIES = 32;                 // столько же терпит Linux (QH_XACTERR_MAX)

constexpr u32 TOK_ACTIVE = 0x80, TOK_HALTED = 0x40, TOK_BUFERR = 0x20, TOK_BABBLE = 0x10,
              TOK_XACT = 0x08, TOK_MISSED = 0x04;
constexpr u32 PID_OUT = 0, PID_IN = 1, PID_SETUP = 2;

// Регистры (смещения от начала операционных).
constexpr u32 R_CMD = 0x00, R_STS = 0x04, R_INTR = 0x08, R_SEG = 0x10, R_ASYNC = 0x18,
              R_CONFIG = 0x40, R_PORT = 0x44;
constexpr u32 STS_IAA = 1u << 5, STS_HALTED = 1u << 12;
constexpr u32 CMD_RUN = 1, CMD_RESET = 2, CMD_ASE = 1u << 5, CMD_IAAD = 1u << 6;
constexpr u32 PS_CCS = 1, PS_CSC = 2, PS_PE = 4, PS_PEC = 8, PS_OCC = 0x20, PS_RESET = 1u << 8,
              PS_POWER = 1u << 12, PS_OWNER = 1u << 13;
constexpr u32 PS_W1C = PS_CSC | PS_PEC | PS_OCC;

struct Ehci {
    volatile u8* cap = nullptr;
    volatile u8* op = nullptr;
    int nports = 0;
    u8* qhMem = nullptr; u32 qhPhys = 0;
    u8* tdMem = nullptr; u32 tdPhys = 0;
    u8* bounce = nullptr; u32 bouncePhys = 0;
    bool qhUsed[QH_POOL] = {};
    u32 asked[TD_POOL + 1] = {};  // сколько байт просили у каждого qTD
};
Ehci g_e[MAX_EHCI];

inline u32 rd(Ehci& e, u32 off) { return *reinterpret_cast<volatile u32*>(e.op + off); }
inline void wr(Ehci& e, u32 off, u32 v) { *reinterpret_cast<volatile u32*>(e.op + off) = v; }
inline void mb() { asm volatile("mfence" ::: "memory"); }

Qh& qh(Ehci& e, int i) { return *reinterpret_cast<Qh*>(e.qhMem + i * QH_STRIDE); }
u32 qhAddr(Ehci& e, int i) { return e.qhPhys + (u32)(i * QH_STRIDE); }
Qtd& td(Ehci& e, int i) { return *reinterpret_cast<Qtd*>(e.tdMem + i * TD_STRIDE); }
u32 tdAddr(Ehci& e, int i) { return e.tdPhys + (u32)(i * TD_STRIDE); }

bool waitBit(Ehci& e, u32 off, u32 bit, bool set, u32 ms) {
    u64 end = nowMs() + ms;
    while (((rd(e, off) & bit) != 0) != set) {
        if (nowMs() > end) return false;
        sleepMs(1);
    }
    return true;
}

// Забрать контроллер у BIOS: иначе он через SMI продолжает изображать клавиатуру PS/2.
void biosHandoff(const pci::Device& d, u32 hcc) {
    u8 off = (u8)((hcc >> 8) & 0xFF);
    for (int guard = 0; off >= 0x40 && guard < 8; ++guard) {
        u32 v = pci::read32(d.bus, d.slot, d.func, off);
        if ((v & 0xFF) == 1) {
            pci::write32(d.bus, d.slot, d.func, off, v | (1u << 24));
            u64 end = nowMs() + 1000;
            while ((pci::read32(d.bus, d.slot, d.func, off) & (1u << 16)) && nowMs() < end) sleepMs(10);
            v = pci::read32(d.bus, d.slot, d.func, off);
            if (v & (1u << 16)) {
                klog::f("ehci: BIOS не отдал контроллер за 1 с, забираю сам\n");
                pci::write32(d.bus, d.slot, d.func, off, (v & ~(1u << 16)) | (1u << 24));
            }
            pci::write32(d.bus, d.slot, d.func, off + 4, 0);   // SMI от USB больше не нужны
        }
        off = (u8)((v >> 8) & 0xFF);
    }
}

void* dmaPages(u32 n, u32& phys) {
    u64 p = n == 1 ? pmm::allocBelow(0x100000000ull) : pmm::allocContiguousBelow(n, 0x100000000ull);
    if (!p) return nullptr;
    phys = (u32)p;
    void* v = pmm::phys2virt(p);
    memset(v, 0, n * 4096);
    return v;
}

bool initOne(Ehci& e, const pci::Device& d) {
    u64 base = pci::bar(d, 0);
    if (!base) return false;
    pci::enableBusMaster(d);
    e.cap = static_cast<volatile u8*>(vmm::mapMmio(base, 0x1000));
    if (!e.cap) return false;
    e.op = e.cap + *e.cap;
    u32 hcs = *reinterpret_cast<volatile u32*>(e.cap + 4);
    u32 hcc = *reinterpret_cast<volatile u32*>(e.cap + 8);
    e.nports = (int)(hcs & 0xF);
    biosHandoff(d, hcc);

    wr(e, R_CMD, rd(e, R_CMD) & ~CMD_RUN);
    if (!waitBit(e, R_STS, STS_HALTED, true, 50)) klog::f("ehci: контроллер не остановился\n");
    wr(e, R_CMD, CMD_RESET);
    if (!waitBit(e, R_CMD, CMD_RESET, false, 250)) { klog::f("ehci: сброс не прошёл\n"); return false; }

    e.qhMem = static_cast<u8*>(dmaPages(1, e.qhPhys));
    e.tdMem = static_cast<u8*>(dmaPages(1, e.tdPhys));
    e.bounce = static_cast<u8*>(dmaPages(BOUNCE / 4096, e.bouncePhys));
    if (!e.qhMem || !e.tdMem || !e.bounce) { klog::f("ehci: нет памяти ниже 4 ГиБ\n"); return false; }

    // Голова кольца: сама ничего не передаёт, только замыкает кольцо (бит H).
    Qh& h = qh(e, 0);
    h.horiz = qhAddr(e, 0) | 2;
    h.epChar = (1u << 15) | (2u << 12) | (64u << 16);
    h.epCap = 1u << 30;
    h.next = 1; h.alt = 1; h.token = TOK_HALTED;
    e.qhUsed[0] = true;
    Qtd& dummy = td(e, TD_DUMMY);
    dummy.next = 1; dummy.alt = 1; dummy.token = 0;

    if (hcc & 1) wr(e, R_SEG, 0);
    wr(e, R_INTR, 0);
    wr(e, R_STS, 0x3F);
    wr(e, R_ASYNC, qhAddr(e, 0));
    wr(e, R_CMD, (8u << 16) | CMD_ASE | CMD_RUN);
    if (!waitBit(e, R_STS, STS_HALTED, false, 50)) { klog::f("ehci: контроллер не запустился\n"); return false; }
    wr(e, R_CONFIG, 1);          // все порты теперь наши, лишние отдадим компаньонам
    sleepMs(5);
    if (hcs & 0x10)
        for (int p = 0; p < e.nports; ++p) {
            u32 v = rd(e, R_PORT + 4 * p);
            wr(e, R_PORT + 4 * p, (v & ~PS_W1C) | PS_POWER);
        }
    sleepMs(20);
    return true;
}

// --- Очередь ---

int allocQh(Ehci& e) {
    for (int i = 1; i < QH_POOL; ++i) if (!e.qhUsed[i]) { e.qhUsed[i] = true; return i; }
    return -1;
}

int openQh(Ehci& e, Pipe& p, bool control) {
    if (p.hcData > 0) return p.hcData;
    int i = allocQh(e);
    if (i < 0) return -1;
    Qh& q = qh(e, i);
    memset(&q, 0, sizeof(Qh));
    q.epChar = p.addr | ((u32)(p.ep & 0xF) << 8) | (2u << 12) | (control ? (1u << 14) : 0) |
               ((u32)(p.mps & 0x7FF) << 16);
    q.epCap = 1u << 30;
    q.next = 1; q.alt = 1; q.token = 0;
    mb();
    Qh& h = qh(e, 0);
    q.horiz = h.horiz;
    mb();
    h.horiz = qhAddr(e, i) | 2;
    mb();
    p.hcData = i;
    return i;
}

// Вынуть QH из кольца и дождаться, пока контроллер его забудет (Interrupt on Async Advance).
void closeQh(Ehci& e, int i) {
    if (i <= 0 || i >= QH_POOL || !e.qhUsed[i]) return;
    u32 target = qhAddr(e, i);
    int prev = 0;
    for (int guard = 0; guard < QH_POOL; ++guard) {
        u32 link = qh(e, prev).horiz & ~0x1Fu;
        if (link == target) break;
        prev = (int)((link - e.qhPhys) / QH_STRIDE);
        if (prev == 0) { e.qhUsed[i] = false; return; }   // его в кольце и не было
    }
    qh(e, prev).horiz = qh(e, i).horiz;
    mb();
    wr(e, R_STS, STS_IAA);
    wr(e, R_CMD, rd(e, R_CMD) | CMD_IAAD);
    waitBit(e, R_STS, STS_IAA, true, 100);
    wr(e, R_STS, STS_IAA);
    e.qhUsed[i] = false;
}

void fillTd(Ehci& e, int i, u32 next, u32 alt, u32 pid, u32 len, u32 phys, bool toggle) {
    Qtd& t = td(e, i);
    t.next = next; t.alt = alt;
    t.token = (toggle ? 1u << 31 : 0) | (len << 16) | (3u << 10) | (pid << 8) | TOK_ACTIVE;
    t.buf[0] = phys;
    for (int k = 1; k < 5; ++k) t.buf[k] = (phys & ~0xFFFu) + (u32)k * 0x1000;
    for (int k = 0; k < 5; ++k) t.bufHi[k] = 0;
    e.asked[i] = len;
}

// Пустить цепочку qTD 0..n-1 в очередь QH qi и дождаться. Возвращает байт, прошедших
// в qTD с first по last, или ошибку. stopOnShort: короткий пакет на приёме - конец
// передачи (накопитель); в управляющей после короткого ответа идёт стадия статуса.
int runChain(Ehci& e, int qi, int n, int first, int last, bool stopOnShort, u32 timeoutMs) {
    Qh& q = qh(e, qi);
    q.alt = 1;
    q.next = tdAddr(e, 0);
    mb();
    q.token &= 1u << 31;              // снять Halted, сохранить чередование DATA0/1
    mb();
    u64 end = nowMs() + timeoutMs;
    u32 spins = 0;
    int retries = 0;
    for (;;) {
        int bytes = 0;
        bool pending = false, shortIn = false;
        for (int i = 0; i < n; ++i) {
            u32 tok = td(e, i).token;
            // Сбой на линии, три попытки контроллера кончились. Место в передаче и чередование
            // лежат в QH, поэтому её можно продолжить с того же пакета, а не сбрасывать флешку:
            // сброс и повтор на старых ноутбуках растягивали чтение на минуты.
            if ((tok & (TOK_HALTED | TOK_XACT | TOK_BABBLE | TOK_BUFERR)) == (TOK_HALTED | TOK_XACT) &&
                !((tok >> 10) & 3) && retries < SOFT_RETRIES) {
                ++retries; ++g_softRetries;
                u32 again = (tok & ~(TOK_HALTED | TOK_XACT)) | TOK_ACTIVE | (3u << 10);
                td(e, i).token = again;
                mb();
                q.token = again;
                mb();
                pending = true;
                break;
            }
            if (tok & TOK_HALTED)
                return (tok & (TOK_BABBLE | TOK_BUFERR | TOK_XACT | TOK_MISSED)) ? X_ERR : X_STALL;
            if (tok & TOK_ACTIVE) { pending = true; break; }
            if (i < first || i > last) continue;
            u32 left = (tok >> 16) & 0x7FFF;
            bytes += (int)(e.asked[i] - left);
            if (stopOnShort && left) { shortIn = true; break; }
        }
        if (!pending || shortIn) return bytes;
        if (nowMs() > end) return X_TIMEOUT;
        waitStep(spins);
    }
}

// --- Операции ---

int opPorts(void* c) { return static_cast<Ehci*>(c)->nports; }

int opPortStatus(void* c, int p) {
    Ehci& e = *static_cast<Ehci*>(c);
    u32 off = R_PORT + 4 * (u32)p;
    u32 v = rd(e, off);
    // Порт у компаньона: обратно его забирает opReclaim, когда отключение увидел сам
    // компаньон. По битам EHCI этого не понять: у отданного порта CCS тут читается 0,
    // и порт забирался назад сразу - устройство на UHCI отваливалось и опознавалось по
    // кругу раз в секунду (считыватель Broadcom 0a5c:5800 на Dell M6400).
    if (v & PS_OWNER) {
        if (v & PS_W1C) wr(e, off, v);   // снять флаги изменений
        return 0;
    }
    int r = (v & PS_CCS) ? 1 : 0;
    if (v & PS_CSC) { r |= 2; wr(e, off, v & ~(PS_PEC | PS_OCC)); }
    return r;
}

int opPortReset(void* c, int p) {
    Ehci& e = *static_cast<Ehci*>(c);
    u32 off = R_PORT + 4 * (u32)p;
    u32 v = rd(e, off);
    if (!(v & PS_CCS)) return -1;
    // Линия в состоянии K - низкая скорость, это сразу к компаньону.
    if (((v >> 10) & 3) == 1) { wr(e, off, (v & ~PS_W1C) | PS_OWNER); return PORT_HANDED_OFF; }
    wr(e, off, (v & ~PS_W1C & ~PS_PE) | PS_RESET);
    sleepMs(50);
    wr(e, off, rd(e, off) & ~PS_W1C & ~PS_RESET);
    waitBit(e, off, PS_RESET, false, 10);
    sleepMs(5);
    v = rd(e, off);
    if (!(v & PS_CCS)) return -1;
    // После сброса порт не включился - устройство полной скорости, тоже к компаньону.
    if (!(v & PS_PE)) { wr(e, off, (v & ~PS_W1C) | PS_OWNER); return PORT_HANDED_OFF; }
    wr(e, off, v);               // снять флаги изменений
    return SPEED_HIGH;
}

int opControl(void* c, Pipe& p, const Setup& s, void* data) {
    Ehci& e = *static_cast<Ehci*>(c);
    if (s.len > 4096) return X_ERR;
    int qi = openQh(e, p, true);
    if (qi < 0) return X_ERR;
    bool in = s.rt & 0x80;
    u32 setupPhys = e.bouncePhys + BOUNCE - 64;
    memcpy(e.bounce + BOUNCE - 64, &s, 8);
    if (!in && s.len && data) memcpy(e.bounce, data, s.len);
    int n = 0;
    fillTd(e, n, tdAddr(e, n + 1), 1, PID_SETUP, 8, setupPhys, false); ++n;
    int first = n, last = n - 1;
    if (s.len) {
        fillTd(e, n, tdAddr(e, n + 1), 1, in ? PID_IN : PID_OUT, s.len, e.bouncePhys, true);
        last = n; ++n;
    }
    fillTd(e, n, 1, 1, (in && s.len) ? PID_OUT : PID_IN, 0, e.bouncePhys, true); ++n;
    int r = runChain(e, qi, n, first, last, false, 1000);
    if (r == X_TIMEOUT || r == X_ERR) { closeQh(e, qi); p.hcData = -1; }
    if (r > 0 && in && data) memcpy(data, e.bounce, (u32)r);
    return r;
}

int opBulk(void* c, Pipe& p, void* data, u32 len) {
    Ehci& e = *static_cast<Ehci*>(c);
    if (len > XFER_MAX || !len) return X_ERR;
    int qi = openQh(e, p, false);
    if (qi < 0) return X_ERR;
    if (!p.in) memcpy(e.bounce, data, len);
    int n = 0;
    for (u32 off = 0; off < len; off += TD_BYTES) {
        u32 chunk = len - off > TD_BYTES ? TD_BYTES : len - off;
        bool lastTd = off + chunk >= len;
        // На приёме короткий пакет уводит очередь в пустышку: остальные qTD не трогаются.
        fillTd(e, n, lastTd ? 1 : tdAddr(e, n + 1), p.in ? tdAddr(e, TD_DUMMY) : 1,
               p.in ? PID_IN : PID_OUT, chunk, e.bouncePhys + off, false);
        ++n;
    }
    int r = runChain(e, qi, n, 0, n - 1, p.in, 5000);
    if (r == X_TIMEOUT || r == X_ERR) { closeQh(e, qi); p.hcData = -1; }
    if (r > 0 && p.in) memcpy(data, e.bounce, (u32)r);
    return r;
}

// Высокоскоростные мыши и клавиатуры за EHCI нам не попадаются: им место на UHCI.
bool opIntrOpen(void*, int, Pipe&, u16) { return false; }
int  opIntrPoll(void*, int, u8*) { return X_ERR; }
void opIntrClose(void*, int) {}

// Устройство на порту компаньона ушло: порт снова наш, следующая флешка пойдёт на 480.
void opReclaim(void* c, int p) {
    Ehci& e = *static_cast<Ehci*>(c);
    if (p < 0 || p >= e.nports) return;
    u32 off = R_PORT + 4 * (u32)p;
    u32 v = rd(e, off);
    if ((v & PS_OWNER) && !(v & PS_CCS)) wr(e, off, v & ~PS_W1C & ~PS_OWNER);
}

void opPipeClose(void* c, Pipe& p) {
    if (p.hcData > 0) closeQh(*static_cast<Ehci*>(c), p.hcData);
    p.hcData = -1;
}

const HcOps OPS = { "EHCI", opPorts, opPortStatus, opPortReset, opControl, opBulk,
                    opIntrOpen, opIntrPoll, opIntrClose, opPipeClose, opReclaim, XFER_MAX };
}

int ehciInit(Hc* out, int max) {
    pci::Device devs[MAX_EHCI];
    int n = pci::findAll(0x0C, 0x03, 0x20, devs, MAX_EHCI);
    int got = 0;
    for (int i = 0; i < n && got < max; ++i) {
        Ehci& e = g_e[got];
        if (!initOne(e, devs[i])) {
            klog::f("ehci: %04x:%04x не завёлся\n", devs[i].vendor, devs[i].device);
            continue;
        }
        klog::f("ehci: %04x:%04x на %02x:%02x.%d, портов %d\n", devs[i].vendor, devs[i].device,
                devs[i].bus, devs[i].slot, devs[i].func, e.nports);
        out[got].ops = &OPS; out[got].ctx = &e; out[got].high = true;
        out[got].vendor = devs[i].vendor; out[got].device = devs[i].device;
        out[got].bus = devs[i].bus; out[got].slot = devs[i].slot; out[got].func = devs[i].func;
        u32 hcs = *reinterpret_cast<volatile u32*>(e.cap + 4);
        out[got].perCompanion = (int)((hcs >> 8) & 0xF);
        ++got;
    }
    return got;
}
}
