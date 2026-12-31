// ЫвакОС - драйвер Wi-Fi Atheros AR9300 и новее (AR9380, AR9462, AR9485, AR9565).
// С чипом работает ath9k_hw из Linux (лицензия ISC, kernel/third_party/ath9k), обвязка
// в third_party/ath9k_compat. Здесь память, поток, связь со Station и системой.
#include "ath9k.hpp"
#include "station.hpp"
#include "wificard.hpp"
#include "../cpu/pit.hpp"
#include "../drivers/hwinfo.hpp"
#include "../drivers/pci.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include "../mem/pmm.hpp"
#include "../mem/vmm.hpp"
#include "../sched/sched.hpp"
#include "../../third_party/ath9k_compat/yvak_ath.h"

namespace yvak::net::ath9k {
namespace {
constexpr u32 MMIO_LEAST = 0x20000, MMIO_MOST = 0x80000;   // у AR9462 есть регистры и за 0x20000
constexpr u64 BELOW_4G = 0x100000000ull, PAGE = 4096;
constexpr u16 ATHEROS = 0x168C;
constexpr int PCI_COMMAND = 4, PCI_BAR0 = 0x10, MEMORY_ON = 1 << 1, NO_INTX = 1 << 10;
constexpr int MAINTAIN_MS = 100, SWITCH_MS = 1000, STUCK_MS = 1500;
constexpr u8 CHANNELS_2G = 13;
constexpr u8 CHANNELS[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 36, 40, 44, 48, 52, 56, 60, 64,
                            100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 149, 153, 157, 161, 165 };
constexpr struct { u16 device; const char* name; } MODELS[] = {
    { 0x0030, "Atheros AR9380" }, { 0x0032, "Atheros AR9485" }, { 0x0033, "Atheros AR9580" },
    { 0x0034, "Atheros AR9462" }, { 0x0036, "Atheros AR9565" }, { 0x0037, "Atheros AR1111" },
};
enum Order { STAY, TURN_ON, TURN_OFF };

struct Card {
    bool found = false, up = false, registered = false, blocked = false, thread = false;
    pci::Device dev;
    const char* name = "нет";
    const char* state = "не искали";
    volatile u8* mmio = nullptr;
    u32 mmioSize = 0;
    yvak_ath_memory mem{};
    volatile int order = STAY;
    int channel = 0, aid = 0;
    u8 bssid[6] = {};
    unsigned lastTx = 0;
    u64 sentAt = 0;
} g;
Station g_station;

int frequency(int channel) { return channel <= 13 ? 2407 + channel * 5 : 5000 + channel * 5; }

// ---------------- Радио для Station ----------------
Sent transmit(u8* f, int n, bool data) { return yvak_ath_send(f, n, data) ? Sent::OK : Sent::BUSY; }
bool tune(int channel, bool scanning) {
    g.channel = channel;
    if (yvak_ath_channel(frequency(channel), scanning)) return true;
    if (yvak_ath_channel(frequency(channel), scanning)) return true;
    klog::f("ath9k: сброс на канале %d не прошёл\n", channel);
    return false;
}
void associate(const u8 bssid[6], int aid) {
    memcpy(g.bssid, bssid, 6); g.aid = aid;
    yvak_ath_associate(bssid, (unsigned)aid);
}
void power(bool on) { if (!on) yvak_ath_sleep(); }
void heard(const u8* f, int n, int dbm) { g_station.heard(const_cast<u8*>(f), n, dbm); }

bool send(Netif*, const u8* f, int n) { return g.up && g_station.send(f, n); }
int  poll(Netif*, u8* f, int cap) { return g_station.poll(f, cap); }
bool setRadio(bool on) { return g_station.setRadio(on && !g.blocked) && g.up; }
bool scan() { return g.up && !g.blocked && g_station.scan(); }
bool connect(const wifi::Ap& ap, const u8 pmk[32]) { return g.up && !g.blocked && g_station.connect(ap, pmk); }
void disconnect() { g_station.disconnect(); }

// ---------------- Включение ----------------
bool block(void*& virt, unsigned& phys, int bytes) {
    if (virt) return true;
    u64 p = pmm::allocContiguousBelow((u64)(bytes + (int)PAGE - 1) / PAGE, BELOW_4G);
    if (!p) return false;
    phys = (unsigned)p;
    virt = pmm::phys2virt(p);
    memset(virt, 0, (usize)bytes);
    return true;
}

// Размер окна карта сообщает сама: в адрес пишутся единицы, младшие биты остаются нулями.
u32 windowSize(const pci::Device& d) {
    const u32 command = pci::read32(d.bus, d.slot, d.func, PCI_COMMAND) & 0xffff;
    const u32 address = pci::read32(d.bus, d.slot, d.func, PCI_BAR0);
    pci::write32(d.bus, d.slot, d.func, PCI_COMMAND, command & ~(u32)MEMORY_ON);
    pci::write32(d.bus, d.slot, d.func, PCI_BAR0, 0xffffffff);
    const u32 mask = pci::read32(d.bus, d.slot, d.func, PCI_BAR0) & ~15u;
    pci::write32(d.bus, d.slot, d.func, PCI_BAR0, address);
    pci::write32(d.bus, d.slot, d.func, PCI_COMMAND, command);
    const u32 size = mask ? ~mask + 1 : 0;
    return size < MMIO_LEAST ? 0 : size > MMIO_MOST ? MMIO_MOST : size;
}

bool fail(const char* why) { g.state = why; klog::f("ath9k: %s\n", why); return false; }

bool bringUp() {
    wificard::keepAwake(g.dev);
    if (!g.mmio) {
        u64 bar = pci::bar(g.dev, 0);
        if (!bar) return fail("у карты нет окна регистров");
        g.mmioSize = windowSize(g.dev);
        if (!g.mmioSize) return fail("окно регистров карты слишком мало");
        g.mmio = static_cast<volatile u8*>(vmm::mapMmio(bar, g.mmioSize));
        if (!g.mmio) return fail("не отобразилась память карты");
    }
    if (!block(g.mem.rx, g.mem.rx_phys, YVAK_ATH_RX_BYTES) || !block(g.mem.tx, g.mem.tx_phys, YVAK_ATH_TX_BYTES) ||
        !block(g.mem.status, g.mem.status_phys, YVAK_ATH_STATUS_BYTES)) return fail("не хватило памяти ниже 4 ГБ");
    pci::enableBusMaster(g.dev);
    // Кольца опрашиваются, поэтому линия прерывания карте не нужна.
    u32 command = pci::read32(g.dev.bus, g.dev.slot, g.dev.func, PCI_COMMAND) & 0xffff;
    pci::write32(g.dev.bus, g.dev.slot, g.dev.func, PCI_COMMAND, command | NO_INTX);

    g.state = "включаю";
    const u64 from = nowMs();
    if (!yvak_ath_open(g.mmio, g.mmioSize, g.dev.device, &g.mem)) return fail(yvak_ath_error());
    Netif& nif = g_station.netif();
    yvak_ath_mac(nif.mac);
    const unsigned v = yvak_ath_version();
    klog::f("ath9k: %s, версия %x.%u, 5 ГГц %s, MAC %02x:%02x:%02x:%02x:%02x:%02x, готова за %u мс\n", g.name, v >> 8, v & 255,
            yvak_ath_has_5ghz() ? "есть" : "нет", nif.mac[0], nif.mac[1], nif.mac[2], nif.mac[3], nif.mac[4], nif.mac[5], (unsigned)(nowMs() - from));
    g.blocked = yvak_ath_rf_blocked();

    Radio radio;
    radio.transmit = transmit; radio.tune = tune; radio.associate = associate; radio.power = power;
    radio.channels = CHANNELS;
    radio.channelCount = yvak_ath_has_5ghz() ? (int)sizeof CHANNELS : CHANNELS_2G;
    radio.dwellMs = 130;                            // маяк приходит раз в 102 мс
    g_station.begin(radio);
    if (!g.registered) {
        nif.send = send; nif.poll = poll;
        nif.kind = 2;
        usize n = strlen(g.name);
        memcpy(nif.desc, g.name, n + 1);
        if (addIf(&nif) < 0) { yvak_ath_close(); return fail("нет места для ещё одной сети"); }
        wifi::registerDriver({ g.name, setRadio, scan, connect, disconnect });
        g.registered = true;
    }
    if (g.blocked) klog::f("ath9k: радио выключено кнопкой на корпусе\n");
    g.state = nullptr;
    g.up = true;
    return true;
}

void shutDown() {
    if (!g.up) return;
    g_station.down();
    g_station.forget();
    g.up = false;
    yvak_ath_close();
    removeIf(&g_station.netif());
    wifi::unregisterDriver(g.name);
    g.registered = false;
    g.state = "выключена";
}

// ---------------- Поток ----------------
void watchSwitch() {
    bool now = yvak_ath_rf_blocked();
    if (now == g.blocked) return;
    g.blocked = now;
    klog::f("ath9k: радио %s кнопкой на корпусе\n", now ? "выключено" : "включено");
    g_station.setRadio(!now && wifi::radioOn());
}

// Передача встала: чип сбрасывается на том же канале, подключение при этом живёт.
void watchStuck(u64 now) {
    yvak_ath_stats s;
    yvak_ath_get_stats(&s);
    if (s.tx != g.lastTx || !s.queued) { g.lastTx = s.tx; g.sentAt = now; return; }
    if (now - g.sentAt < STUCK_MS) return;
    klog::f("ath9k: передача стоит %u мс, сбрасываю чип\n", (unsigned)(now - g.sentAt));
    g.sentAt = now;
    if (tune(g.channel, g_station.scanning())) yvak_ath_associate(g.bssid, (unsigned)g.aid);
}

void run() {
    u64 maintain = 0, look = 0, busy = 0;
    for (;;) {
        const int order = g.order;
        if (order == TURN_ON) { shutDown(); bringUp(); g.order = STAY; }
        else if (order == TURN_OFF) { shutDown(); g.order = STAY; }
        if (!g.up) { sched::nap(100); continue; }
        const u64 now = nowMs();
        int frames = 0;
        if (g_station.wantsRadio()) { frames = yvak_ath_receive(heard, 64); yvak_ath_reap(); }
        g_station.service();
        if (now - maintain >= MAINTAIN_MS && g_station.linked()) { maintain = now; yvak_ath_maintain(); }
        if (now - look >= SWITCH_MS) { look = now; watchSwitch(); }
        if (g_station.wantsRadio()) watchStuck(now);
        if (frames) busy = now;
        // Идёт обмен - опрос раз в миллисекунду, тишина - реже: 128 буферов хватает с запасом.
        sched::nap(!g_station.wantsRadio() ? 20 : now - busy < 50 ? 1 : 4);
    }
}

bool order(Order what) {
    if (!g.found) { g.state = "карты нет"; return false; }
    if (!g.thread) startThread();
    g.order = what;
    for (int i = 0; i < 500 && g.order != STAY; ++i) sched::nap(10);
    return g.up;
}
}

bool probe() {
    pci::Device devs[8];
    int n = pci::findAll(0x02, 0x80, 0xFF, devs, 8);
    for (int i = 0; i < n; ++i) {
        if (devs[i].vendor != ATHEROS) continue;
        g.name = "Atheros (не поддерживается)";
        g.state = "карта старее AR9300, драйвера нет";
        for (const auto& m : MODELS) if (m.device == devs[i].device) { g.found = true; g.name = m.name; g.state = "найдена"; }
        g.dev = devs[i];
        klog::f("ath9k: %s (168c:%04x) на %d:%d.%d\n", g.name, devs[i].device, devs[i].bus, devs[i].slot, devs[i].func);
        return g.found;
    }
    return false;
}

void startThread() {
    if (!g.found || g.thread) return;
    g.thread = true;
    g.order = TURN_ON;
    int id = sched::create(run, 64 * 1024);
    sched::setName(id, "Wi-Fi");
    sched::setAnyCpu(id);
}

bool present() { return g.found; }
const char* name() { return g.name; }
const char* status() { return g.state ? g.state : g.blocked ? "радио выключено кнопкой на корпусе" : g_station.status(); }
bool start() { return order(TURN_ON); }
void stop() { order(TURN_OFF); }

void info(void (*out)(const char*)) {
    out("Карта: "); out(g.name); out("\nСостояние: "); out(status()); out("\n");
    if (!g.up) return;
    yvak_ath_stats s;
    yvak_ath_get_stats(&s);
    auto put = [&](const char* label, long v, const char* unit) {
        char b[24]; int k = sizeof b; b[--k] = 0;
        unsigned long u = v < 0 ? (unsigned long)-v : (unsigned long)v;
        do b[--k] = (char)('0' + u % 10); while (u /= 10);
        if (v < 0) b[--k] = '-';
        out(label); out(b + k); out(unit);
    };
    put("Канал: ", g.channel, "\n");
    put("Скорость передачи: ", (long)s.rate_kbps / 1000, " Мбит/с\n");
    put("Шум: ", s.noise, " дБм\n");
    put("Принято кадров: ", s.rx, ""); put(", испорченных ", s.rx_bad, "\n");
    put("Передано: ", s.tx, ""); put(", не дошло ", s.tx_failed, ""); put(", повторов ", s.tx_retries, "\n");
    put("Сбросов чипа: ", s.resets, ""); put(", неудачных ", s.reset_failed, "\n");
}
}

// ---------------- Что нужно файлам ath9k от ядра ----------------
extern "C" {
void yvak_ath_udelay(unsigned us) {
    using namespace yvak;
    // Долгие ожидания отдают процессор, короткие считаются по TSC.
    if (us >= 2000) { sched::nap((int)(us / 1000) + 1); return; }
    auto tsc = [] { u32 lo, hi; asm volatile("rdtsc" : "=a"(lo), "=d"(hi)); return (u64)hi << 32 | lo; };
    const u64 hz = hw::cpu().tscHz ? hw::cpu().tscHz : 3000000000ull, until = tsc() + hz / 1000000 * us;
    while (tsc() < until) asm volatile("pause");
}
void yvak_ath_log(const char* fmt, ...) {
    __builtin_va_list args;
    __builtin_va_start(args, fmt);
    yvak::klog::vf(fmt, args);
    __builtin_va_end(args);
}
unsigned long yvak_ath_ms() { return yvak::net::nowMs(); }
void* yvak_ath_alloc(size_t n) { void* p = yvak::heap::kmalloc(n); if (p) memset(p, 0, n); return p; }
void yvak_ath_free(void* p) { yvak::heap::kfree(p); }
}
