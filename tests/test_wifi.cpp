// Wi-Fi на хосте: настоящие ath9k_hw, обвязка и Station против поддельного чипа AR9462 и
// поддельной точки доступа с WPA2. Чип знает ровно то, на что смотрит драйвер: кольца
// приёма и передачи, питание, готовность калибровок.
#include <sys/mman.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include <bearssl.h>
#include "net/station.hpp"
#include "net/ccmp.hpp"
#include "../kernel/third_party/ath9k_compat/yvak_ath.h"
using namespace yvak;
using namespace yvak::net;

static int bad = 0;
#define CHECK(x) do { if (!(x)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #x); ++bad; } } while (0)
typedef std::vector<u8> Bytes;

// ---------------- Ядро понарошку ----------------
static u64 g_us = 1000000;
static bool g_verbose = false;
static std::string g_log, g_error;
static int g_state = 0;
static std::map<std::string, wifi::Ap> g_aps;
static bool g_scanDone = false;
namespace yvak::net {
u64 nowMs() { return g_us / 1000; }
namespace tls { void randomBytes(void* o, int n) { for (int i = 0; i < n; ++i) static_cast<u8*>(o)[i] = (u8)rand(); } }
namespace wifi {
bool radioOn() { return true; }
void reportScanStart() { g_aps.clear(); g_scanDone = false; }
void reportScanDone() { g_scanDone = true; }
void reportAp(const Ap& a) { g_aps[a.ssid] = a; }
void reportSignal(int) {}
void reportState(int s, const char* e) { g_state = s; g_error = e ? e : ""; }
}
}
namespace yvak::sched { void yield() {} int noteLocked(void*, u8) { return 0; } void noteUnlocked(void*, u8, int) {} }
namespace yvak::klog {
void vf(const char* f, va_list a) { char b[512]; vsnprintf(b, sizeof b, f, a); g_log += b; if (g_verbose) fputs(b, stdout); }
void f(const char* f, ...) { va_list a; va_start(a, f); vf(f, a); va_end(a); }
}
extern "C" {
void yvak_ath_udelay(unsigned us) { g_us += us; }
unsigned long yvak_ath_ms(void) { return g_us / 1000; }
void yvak_ath_log(const char* f, ...) { va_list a; va_start(a, f); klog::vf(f, a); va_end(a); }
void* yvak_ath_alloc(size_t n) { return calloc(1, n); }
void yvak_ath_free(void* p) { free(p); }
}

// ---------------- Чип ----------------
struct Chip {
    std::map<u32, u32> reg;
    std::deque<u32> lp, hp;
    std::vector<u16> eeprom = std::vector<u16>(0x800, 0xffff);
    u32 ring = 0, ringEnd = 0, ringAt = 0;
    int unknown = 0, stops = 0, drop = 0, failures = 0;
    bool stuck = false;
    std::function<void(const Bytes&, int rate)> onAir;

    static u32* at(u32 phys) { return reinterpret_cast<u32*>((uintptr_t)phys); }
    u32 read(u32 r) {
        if (r >= 0x80000) { if (unknown++ < 6) printf("чтение %x\n", r); return 0xffffffff; }
        if (r >= 0x2000 && r < 0x4000) { reg[0x4084] = eeprom[(r - 0x2000) >> 2 & 0x7ff]; return 0; }
        switch (r) {
        case 0x4020: return 0x280u << 12 | 2u << 8 | 0xff;       // AR9462 2.0
        case 0x7044: return 2;                                    // RTC проснулся
        case 0x0008: return lp.empty() && hp.empty() && !(reg[8] & 4) ? 0 : reg[0x24] & 0 ;
        case 0xa2c4: return reg[r] & ~3u;                         // калибровка и шум сняты сразу
        case 0xa23c + 4: return 1;                                // радиошина отдана
        }
        if (r >= 0xa00 && r < 0xa28) return 0;                    // очередь передачи пуста
        return reg[r];
    }
    void write(u32 r, u32 v) {
        if (r >= 0x80000) { if (unknown++ < 6) printf("запись %x = %x\n", r, v); return; }
        reg[r] = v;
        if (r == 0x78) lp.push_back(v);
        else if (r == 0x74) hp.push_back(v);
        else if (r == 0x7000 && v) { lp.clear(); hp.clear(); ++stops; }   // сброс забывает буферы
        else if (r == 0x830) ring = ringAt = v;
        else if (r == 0x834) ringEnd = v;
        else if (r >= 0x800 && r < 0x828) transmit(v, (int)(r - 0x800) / 4);
    }
    void transmit(u32 phys, int q) {
        const u32* d = at(phys);
        CHECK(d[0] >> 16 == 0x168c);
        u32 sum = 0;
        for (int i = 0; i < 10; ++i) sum += d[i];
        CHECK((d[10] & 0xffff) == (((sum & 0xffff) + (sum >> 16)) & 0xffff));
        const int len = (int)(d[3] >> 16 & 0xfff);
        CHECK((int)(d[11] & 0xfff) == len + 4);
        if (stuck) return;
        const u8* data = reinterpret_cast<const u8*>(at(d[2]));
        Bytes f(data, data + len);
        const bool lost = drop > 0 && drop--;
        u32* s = at(ringAt);
        const bool fail = failures > 0 && failures--;
        s[0] = 0x168cu << 16 | 1u << 15 | (u32)q << 8 | 9;
        s[3] = (lost ? 2u : 0) | (fail ? 3u << 8 : 0);            // не дошло; число повторов
        s[8] = 1;
        ringAt += 36; if (ringAt >= ringEnd) ringAt = ring;
        if (!lost && onAir) onAir(f, (int)(d[14] & 0xff));
    }
    bool deliver(Bytes f, int rssi = 45, u32 status = 2) {
        auto& q = lp;
        if (q.empty()) return false;
        u32* s = at(q.front()); q.pop_front();
        const int h = (f[0] & 0x0c) == 8 && (f[0] & 0x80) && f.size() >= 26 ? 26 : 24;
        if (h & 3) f.insert(f.begin() + h, 2, 0);                 // чип выравнивает тело кадра
        f.insert(f.end(), 4, 0);
        memcpy(s + 12, f.data(), f.size());
        s[2] = (u32)f.size(); s[5] = (u32)(rssi & 255) << 24;
        s[0] = 0x168cu << 16 | 9;
        s[11] = 1 | status;
        return true;
    }
} chip;
extern "C" unsigned yvak_ath_sim_read(unsigned r) { return chip.read(r); }
extern "C" void yvak_ath_sim_write(unsigned r, unsigned v) { chip.write(r, v); }

#include "wifi_ap.hpp"

// ---------------- Стенд ----------------
static Station st;
static int g_channel = 0;
static bool g_scanning = false;
static Sent radioSend(u8* f, int n, bool d) { return yvak_ath_send(f, n, d) ? Sent::OK : Sent::BUSY; }
static bool radioTune(int c, bool s) { g_channel = c; g_scanning = s; return yvak_ath_channel(c < 14 ? 2407 + 5 * c : 5000 + 5 * c, s); }
static void radioAssoc(const u8 b[6], int aid) { yvak_ath_associate(b, (unsigned)aid); }
static void heard(const u8* f, int n, int dbm) { st.heard(const_cast<u8*>(f), n, dbm); }
static void turn(int ms) {
    for (int i = 0; i < ms; ++i) {
        g_us += 1000;
        if (g_us / 1000 % 100 == 0) { if (g_channel == ap.channel) ap.beacon(); if (st.linked()) yvak_ath_maintain(); }
        yvak_ath_receive(heard, 64); yvak_ath_reap(); st.service();
    }
}
static bool until(std::function<bool()> done, int ms) { while (ms-- && !done()) turn(1); return done(); }
static bool join(const char* pass) {
    wifi::Ap a = g_aps[ap.ssid]; u8 pmk[32]; wpa::pmk(pass, (const u8*)a.ssid, (int)strlen(a.ssid), pmk);
    g_state = 0;
    return st.connect(a, pmk) && until([] { return g_state == wifi::ST_CONNECTED || g_state == wifi::ST_FAILED; }, 20000) && st.linked();
}
static Bytes frame(int seq, int size) { Bytes e(14 + (size_t)size); memcpy(&e[0], "\x02\x11\x22\x33\x44\x55", 6); e[12] = 8; for (int i = 0; i < size; ++i) e[14 + (size_t)i] = (u8)(seq + i * 3); return e; }

int main(int argc, char**) {
    g_verbose = argc > 1;
    auto low = [](int n) { void* p = mmap(nullptr, (size_t)n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0); if (p == MAP_FAILED) { perror("mmap"); exit(1); } return p; };
    yvak_ath_memory m;
    m.rx = low(YVAK_ATH_RX_BYTES); m.rx_phys = (unsigned)(uintptr_t)m.rx;
    m.tx = low(YVAK_ATH_TX_BYTES); m.tx_phys = (unsigned)(uintptr_t)m.tx;
    m.status = low(YVAK_ATH_STATUS_BYTES); m.status_phys = (unsigned)(uintptr_t)m.status;
    // Память карты: пустой блок поверх образца из драйвера, меняет только MAC.
    {
        Bytes b = { 1, 6, 0x02, 0x03, 0x7f, 0x10, 0x20, 0x30 };   // смещение 2, длина 6
        b[0] = 2;
        Bytes w = { (u8)(1u << 5 | 2), 0, (u8)((b.size() & 15) << 4), 1 };
        w.insert(w.end(), b.begin(), b.end());
        int sum = 0; for (u8 x : b) sum += x;
        w.push_back((u8)sum); w.push_back((u8)(sum >> 8));
        int at = 0x3ff; for (u8 x : w) { u16& e = chip.eeprom[(size_t)at / 2]; e = at & 1 ? (u16)((e & 0xff) | x << 8) : (u16)((e & 0xff00) | x); --at; }
        for (int i = 0; i < 4; ++i, --at) { u16& e = chip.eeprom[(size_t)at / 2]; e = at & 1 ? (u16)(e & 0xff) : (u16)(e & 0xff00); }
    }
    ap.air = [](const Bytes& f) { chip.deliver(f); };
    chip.onAir = [](const Bytes& f, int r) { if (g_channel == ap.channel) ap.hear(f, r); };
    int ok = yvak_ath_open(nullptr, 0x80000, 0x34, &m);
    printf("включение: %d %s, версия %x\n%s", ok, yvak_ath_error(), yvak_ath_version(), ok ? "" : g_log.c_str());
    if (!ok) return 1;
    yvak_ath_mac(st.netif().mac);
    const u8* mac = st.netif().mac;
    printf("MAC %02x:%02x:%02x:%02x:%02x:%02x, 5 ГГц %d\n", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], yvak_ath_has_5ghz());
    static const u8 CH[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 36, 40, 44, 48, 100, 149, 165 };
    for (u8 c : CH) CHECK(radioTune(c, true));
    CHECK(chip.lp.size() == YVAK_ATH_RX_LP && chip.hp.size() == YVAK_ATH_RX_HP);

    Radio r; r.transmit = radioSend; r.tune = radioTune; r.associate = radioAssoc; r.channels = CH; r.channelCount = sizeof CH; r.dwellMs = 130;
    st.begin(r);
    CHECK(st.scan()); CHECK(until([] { return g_scanDone; }, 6000));
    CHECK(g_aps.count("Ывак") && g_aps["Ывак"].channel == 6 && g_aps["Ывак"].wpa2 && g_aps["Ывак"].secure);
    CHECK(g_aps["Ывак"].rssi < -30 && g_aps["Ывак"].rssi > -70);

    CHECK(!join("не тот пароль")); CHECK(g_error == "Точка не приняла пароль");
    chip.drop = 2;                                                // первые два кадра потерялись
    CHECK(join("пароль123")); CHECK(ap.keyed && ap.m4 == 1);

    // Туда: очередь длиннее, чем помещается в чип, порядок сохраняется.
    ap.got.clear();
    for (int i = 0; i < 60; ++i) { Bytes e = frame(i, 1400); CHECK(st.send(e.data(), (int)e.size())); }
    turn(40);
    CHECK(ap.got.size() == 60);
    for (size_t i = 0; i < ap.got.size(); ++i) { Bytes e = frame((int)i, 1400); e.erase(e.begin(), e.begin() + 14); CHECK(ap.got[i] == e); }
    // Обратно: простой кадр, QoS с выравниванием, групповой, повтор, открытый.
    u8 buf[2000]; const u8 all[6] = { 255, 255, 255, 255, 255, 255 };
    auto take = [&] { turn(2); return st.poll(buf, sizeof buf); };
    Bytes body(1000); for (size_t i = 0; i < body.size(); ++i) body[i] = (u8)(i * 11);
    ap.data(ap.sta, body, 0x800, true); CHECK(take() == 1014 && !memcmp(buf + 14, body.data(), 1000) && !memcmp(buf, mac, 6) && buf[12] == 8);
    ap.data(ap.sta, body, 0x800, true, true); CHECK(take() == 1014 && !memcmp(buf + 14, body.data(), 1000));
    ap.data(all, body, 0x806, true); CHECK(take() == 1014 && buf[13] == 6);
    --ap.pn; ap.data(ap.sta, body, 0x800, true, true); CHECK(take() == 0);   // счётчик у каждого TID свой
    ap.data(ap.sta, body, 0x800, false); CHECK(take() == 0);
    ap.rekey(); turn(3); CHECK(ap.m4 == 2);
    ap.data(all, body, 0x800, true); CHECK(take() == 1014);
    // Скорость: чистый эфир поднимает её до 54, повторы опускают.
    yvak_ath_stats s;
    for (int k = 0; k < 6; ++k) { for (int i = 0; i < 40; ++i) { Bytes e = frame(i, 300); st.send(e.data(), (int)e.size()); } turn(20); }
    yvak_ath_get_stats(&s); CHECK(s.rate_kbps == 54000);
    chip.failures = 60;
    for (int k = 0; k < 2; ++k) { for (int i = 0; i < 40; ++i) { Bytes e = frame(i, 300); st.send(e.data(), (int)e.size()); } turn(20); }
    yvak_ath_get_stats(&s); CHECK(s.rate_kbps < 54000);
    chip.failures = 0;
    // Долгая тишина: клиент напоминает о себе, связь живёт на маяках, кольца не кончаются.
    ap.nulls = 0; turn(65000); CHECK(st.linked() && ap.nulls >= 2); CHECK(chip.lp.size() == YVAK_ATH_RX_LP);
    // Передача встала: сброс чипа посреди связи её не рвёт.
    chip.stuck = true; for (int i = 0; i < 9; ++i) { Bytes e = frame(i, 100); st.send(e.data(), (int)e.size()); } turn(5);
    yvak_ath_get_stats(&s); CHECK(s.queued == YVAK_ATH_TX_SLOTS);
    chip.stuck = false; CHECK(radioTune(6, false)); yvak_ath_associate(ap.bssid, 5);
    ap.got.clear(); { Bytes e = frame(1, 100); st.send(e.data(), (int)e.size()); } turn(5); CHECK(st.linked() && !ap.got.empty());
    ap.deauth(); turn(2); CHECK(!st.linked() && g_state == wifi::ST_FAILED);
    CHECK(join("пароль123"));
    { int was = ap.channel; ap.channel = 200; turn(31000); CHECK(!st.linked() && g_error == "Сеть недоступна"); ap.channel = was; }
    ap.silent = true; CHECK(!join("пароль123") && g_error == "Нет ответа от сети"); ap.silent = false;
    // Сеть на 5 ГГц.
    ap.channel = 36; g_scanDone = false; CHECK(st.scan() && until([] { return g_scanDone; }, 6000)); CHECK(g_aps["Ывак"].channel == 36); CHECK(join("пароль123"));

    // Чужие кадры: мусор и испорченные настоящие.
    srand(7); int fuzzed = 0;
    for (int k = 0; k < 60000; ++k) {
        Bytes f((size_t)(24 + rand() % 200)); for (u8& b : f) b = (u8)rand();
        static const u8 TYPES[] = { 0x80, 0x50, 0xb0, 0x10, 0x08, 0x88 };
        f[0] = TYPES[rand() % 6]; f[1] = rand() % 2 ? 2 : 0x42;
        memcpy(&f[4], rand() % 4 ? mac : all, 6); memcpy(&f[10], ap.bssid, 6);
        if (rand() % 3 == 0 && f.size() > 140) { const u8 l[] = { 0xaa, 0xaa, 3, 0, 0, 0, 0x88, 0x8e, 2, 3, 0, 95, 2 }; memcpy(&f[24], l, sizeof l); f[0] = 8; f[1] = 2; }
        chip.deliver(f, rand() % 256, rand() % 8 ? 2 : (u32)rand());
        if (k % 32 == 0) turn(1);
        ++fuzzed;
        if (k % 5000 == 0 && !st.linked()) join("пароль123");
    }
    turn(5); while (st.poll(buf, sizeof buf)) {}
    CHECK(join("пароль123"));
    yvak_ath_get_stats(&s);
    printf("кадров принято %u, испорченных %u, передано %u, сбросов %u, мусора %d, вне окна %d\n", s.rx, s.rx_bad, s.tx, s.resets, fuzzed, chip.unknown);
    CHECK(!chip.unknown && !s.reset_failed);
    yvak_ath_sleep(); CHECK(radioTune(1, true));
    yvak_ath_close();
    printf(bad ? "wifi: провалов %d\n" : "wifi: всё сошлось\n", bad);
    return bad != 0;
}
