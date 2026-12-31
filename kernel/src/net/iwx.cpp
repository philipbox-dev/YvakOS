// ЫвакОС - Intel Wi-Fi 6 AX201: PCI, поток и связь с системой. Сам чип в iwx_chip.cpp.
#include "iwx.hpp"
#include "iwx_chip.hpp"
#include "wificard.hpp"
#include "../cpu/pit.hpp"
#include "../drivers/hwinfo.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../mem/pmm.hpp"
#include "../mem/vmm.hpp"
#include "../sched/sched.hpp"

extern "C" const yvak::u8 yvak_iwx_so_hr_fw[], yvak_iwx_so_hr_fw_end[];

namespace yvak::net::iwx {
namespace card {
constexpr u16 INTEL = 0x8086;
constexpr u32 WINDOW = 0x2000;
constexpr u64 BELOW_4G = 0x100000000ull, PAGE = 4096;
constexpr int PCI_COMMAND = 4, NO_INTX = 1 << 10, RETRY_REG = 0x40, SWITCH_MS = 1000;
constexpr struct { u16 device; const char* name; } MODELS[] = { { 0x51f1, "Intel Wi-Fi 6 AX201" } };
enum Order { STAY, TURN_ON, TURN_OFF };

struct Card {
    bool found = false, up = false, blocked = false, thread = false;
    pci::Device dev;
    const char* name = "нет";
    const char* state = "не искали";
    volatile u32* mmio = nullptr;
    volatile int order = STAY;
} g;
Station g_station;

u32 readReg(u32 r) { return g.mmio[r / 4]; }
void writeReg(u32 r, u32 v) { g.mmio[r / 4] = v; }
void* dma(int bytes, u64& phys) {
    const u64 pages = ((u64)bytes + PAGE - 1) / PAGE;
    phys = pmm::allocContiguousBelow(pages, BELOW_4G);
    if (!phys) return nullptr;
    void* v = pmm::phys2virt(phys);
    memset(v, 0, pages * PAGE);
    return v;
}
void delay(int us) {
    if (us >= 1000) { sched::nap(us / 1000); return; }
    auto tsc = [] { u32 lo, hi; asm volatile("rdtsc" : "=a"(lo), "=d"(hi)); return (u64)hi << 32 | lo; };
    const u64 hz = hw::cpu().tscHz ? hw::cpu().tscHz : 3000000000ull, until = tsc() + hz / 1000000 * (u64)us;
    while (tsc() < until) asm volatile("pause");
}

void heard(u8* f, int n, int dbm) { g_station.heard(f, n, dbm); }
bool send(Netif*, const u8* f, int n) { return g.up && g_station.send(f, n); }
int  poll(Netif*, u8* f, int cap) { return g_station.poll(f, cap); }
bool setRadio(bool on) { return g_station.setRadio(on && !g.blocked) && g.up; }
bool scan() { return g.up && !g.blocked && g_station.scan(); }
bool connect(const wifi::Ap& ap, const u8 pmk[32]) { return g.up && !g.blocked && g_station.connect(ap, pmk); }
void disconnect() { g_station.disconnect(); }
bool fail(const char* why) { g.state = why; klog::f("iwx: %s\n", why); return false; }

// Включена ли на шине рассылка допустимых задержек (LTR): прошивке об этом надо сказать.
bool latencyReports(const pci::Device& d) {
    constexpr u8 EXPRESS = 0x10;
    if (!(pci::read32(d.bus, d.slot, d.func, PCI_COMMAND) >> 16 & 0x10)) return false;
    u8 at = (u8)(pci::read32(d.bus, d.slot, d.func, 0x34) & 0xfc);
    for (int i = 0; at >= 0x40 && i < 48; ++i) {
        const u32 head = pci::read32(d.bus, d.slot, d.func, at);
        if ((head & 0xff) == EXPRESS) return pci::read32(d.bus, d.slot, d.func, (u8)(at + 0x28)) & 1 << 10;
        at = (u8)(head >> 8 & 0xfc);
    }
    return false;
}

bool bringUp() {
    const pci::Device& d = g.dev;
    wificard::keepAwake(d);
    // Байт 0x41: срок повтора на шине, с ним карта теряет такты в экономном режиме.
    const u32 retry = pci::read32(d.bus, d.slot, d.func, RETRY_REG);
    if (retry & 0xff00) pci::write32(d.bus, d.slot, d.func, RETRY_REG, retry & ~0xff00u);
    if (!g.mmio) {
        const u64 bar = pci::bar(d, 0);
        if (!bar) return fail("у карты нет окна регистров");
        g.mmio = static_cast<volatile u32*>(vmm::mapMmio(bar, WINDOW));
        if (!g.mmio) return fail("не отобразилась память карты");
    }
    pci::enableBusMaster(d);
    // Кольца опрашиваются, поэтому линия прерывания карте не нужна.
    const u32 c = pci::read32(d.bus, d.slot, d.func, PCI_COMMAND) & 0xffff;
    pci::write32(d.bus, d.slot, d.func, PCI_COMMAND, c | NO_INTX);

    g.state = "включаю";
    const u64 from = nowMs();
    Bus bus;
    bus.read = readReg; bus.write = writeReg; bus.dma = dma; bus.delay = delay;
    bus.ltr = latencyReports(d);
    Netif& nif = g_station.netif();
    if (!attach(bus, yvak_iwx_so_hr_fw, (int)(yvak_iwx_so_hr_fw_end - yvak_iwx_so_hr_fw), nif.mac)) return fail(error());
    g.blocked = !radioAllowed();
    if (g.blocked) klog::f("iwx: радио выключено переключателем на корпусе\n");
    else if (!startChip()) return fail(error());
    g_station.begin(radio());
    nif.send = send; nif.poll = poll;
    nif.kind = 2;
    memcpy(nif.desc, g.name, strlen(g.name) + 1);
    if (addIf(&nif) < 0) { stopChip(); return fail("нет места для ещё одной сети"); }
    wifi::registerDriver({ g.name, setRadio, scan, connect, disconnect });
    klog::f("iwx: %s, 5 ГГц %s, готова за %u мс\n", g.name, has5GHz() ? "есть" : "нет", (unsigned)(nowMs() - from));
    g.state = nullptr;
    g.up = true;
    return true;
}

void shutDown() {
    if (!g.up) return;
    g_station.down();
    g_station.forget();
    g.up = false;
    stopChip();
    removeIf(&g_station.netif());
    wifi::unregisterDriver(g.name);
    g.state = "выключена";
}

void watchSwitch() {
    const bool now = !radioAllowed();
    if (now == g.blocked) return;
    g.blocked = now;
    klog::f("iwx: радио %s переключателем на корпусе\n", now ? "выключено" : "включено");
    g_station.setRadio(!now && wifi::radioOn());
}

void run() {
    u64 look = 0, busy = 0;
    for (;;) {
        const int order = g.order;
        if (order == TURN_ON) { shutDown(); bringUp(); g.order = STAY; }
        else if (order == TURN_OFF) { shutDown(); g.order = STAY; }
        if (!g.up) { sched::nap(100); continue; }
        const u64 now = nowMs();
        const int frames = receive(heard, 64);
        g_station.service();
        if (!service()) {
            klog::f("iwx: перезапускаю карту\n");
            stopChip();
            g_station.down("Карта Wi-Fi перезапущена");
        }
        if (now - look >= SWITCH_MS) { look = now; watchSwitch(); }
        if (frames) busy = now;
        sched::nap(!g_station.wantsRadio() ? 20 : now - busy < 50 ? 1 : 4);
    }
}

bool order(Order what) {
    if (!g.found) { g.state = "карты нет"; return false; }
    if (!g.thread) iwx::startThread();
    g.order = what;
    for (int i = 0; i < 1500 && g.order != STAY; ++i) sched::nap(10);
    return g.up;
}
}
using namespace card;

bool probe() {
    pci::Device devs[8];
    const int n = pci::findAll(0x02, 0x80, 0xFF, devs, 8);
    for (int i = 0; i < n; ++i)
        for (const auto& m : MODELS) {
            if (devs[i].vendor != INTEL || devs[i].device != m.device) continue;
            g.found = true; g.name = m.name; g.state = "найдена"; g.dev = devs[i];
            klog::f("iwx: %s (8086:%04x) на %d:%d.%d\n", m.name, m.device, devs[i].bus, devs[i].slot, devs[i].func);
            return true;
        }
    return false;
}

void startThread() {
    if (!g.found || g.thread) return;
    g.thread = true;
    g.order = TURN_ON;
    const int id = sched::create(run, 64 * 1024);
    sched::setName(id, "Wi-Fi");
    sched::setAnyCpu(id);
}

bool present() { return g.found; }
const char* name() { return g.name; }
const char* status() { return g.state ? g.state : g.blocked ? "радио выключено переключателем на корпусе" : g_station.status(); }
bool start() { return order(TURN_ON); }
void stop() { order(TURN_OFF); }

void info(void (*out)(const char*)) {
    out("Карта: "); out(g.name); out("\nСостояние: "); out(status()); out("\n");
    if (!g.up) return;
    const Stats s = stats();
    auto put = [&](const char* label, long v, const char* unit) {
        char b[24]; int k = sizeof b; b[--k] = 0;
        unsigned long u = v < 0 ? (unsigned long)-v : (unsigned long)v;
        do b[--k] = (char)('0' + u % 10); while (u /= 10);
        if (v < 0) b[--k] = '-';
        out(label); out(b + k); out(unit);
    };
    put("Канал: ", channel(), "\n");
    put("Скорость передачи: ", s.mbps10 / 10, " Мбит/с\n");
    put("Принято кадров: ", (long)s.received, ""); put(", испорченных ", (long)s.bad, "\n");
    put("Передано: ", (long)s.sent, ""); put(", не дошло ", (long)s.failed, ""); put(", повторов ", (long)s.retries, "\n");
    put("Перезапусков: ", (long)s.restarts, "\n");
}
}
