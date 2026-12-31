// Драйвер RTL8192EU на хосте: поддельный чип на USB и поддельная точка доступа с WPA2.
// Чип отвечает на то, чего ждёт драйвер: питание, память карты, загрузка прошивки с проверкой
// каждого байта, регистры радио, калибровка, описания кадров.
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include <bearssl.h>
#include "net/ccmp.hpp"
#include "net/rtl8192eu.hpp"
#include "net/station.hpp"
using namespace yvak;
using namespace yvak::net;
extern "C" const u8 yvak_rtl8192eu_fw[], yvak_rtl8192eu_fw_end[];

static int bad = 0;
#define CHECK(x) do { if (!(x)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #x); ++bad; } } while (0)
typedef std::vector<u8> Bytes;

// ---------------- Ядро понарошку ----------------
static u64 g_us = 1000000;
static std::string g_log, g_error;
static int g_state = 0;
static std::map<std::string, wifi::Ap> g_aps;
static bool g_scanDone = false;
static wifi::Driver g_drv{};
static Netif* g_if = nullptr;
namespace yvak::net {
u64 nowMs() { g_us += 20; return g_us / 1000; }                   // ожидание по часам тоже идёт
int addIf(Netif* n) { g_if = n; return 0; }
void removeIf(Netif*) { g_if = nullptr; }
namespace tls { void randomBytes(void* o, int n) { for (int i = 0; i < n; ++i) static_cast<u8*>(o)[i] = (u8)rand(); } }
namespace wifi {
bool radioOn() { return true; }
void registerDriver(const Driver& d) { g_drv = d; }
void unregisterDriver(const char*) { g_drv = {}; }
void reportScanStart() { g_aps.clear(); g_scanDone = false; }
void reportScanDone() { g_scanDone = true; }
void reportAp(const Ap& a) { g_aps[a.ssid] = a; }
void reportSignal(int) {}
void reportState(int s, const char* e) { g_state = s; g_error = e ? e : ""; }
}
}
namespace yvak::sched { void yield() {} int noteLocked(void*, u8) { return 0; } void noteUnlocked(void*, u8, int) {} }
namespace yvak::klog { void f(const char* f, ...) { char b[512]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); g_log += b; } }

#include "wifi_ap.hpp"

// ---------------- Чип ----------------
struct Chip {
    u8 mem[65536] = {}, efuse[512];
    u32 rf[2][256] = {}, asked[2] = {};                           // asked: какой регистр радио просили прочесть
    Bytes code = Bytes(32768, 0);
    bool gone = false, running = false, brokenFirmware = false, silentPower = false;
    int retries = 0, lost = 0, controls = 0, frames = 0, empties = 0, lastSize = 0, calibrations = 0, temperature = 20;
    Bytes pipe;                                                   // что накопилось на приём
    std::function<void(const Bytes&, int)> onAir;

    u32 get(int r) const { return get32(mem + r); }
    static u32 get32(const u8* p) { return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
    void set(int r, u32 v) { for (int i = 0; i < 4; ++i) mem[r + i] = (u8)(v >> (8 * i)); }
    int channel() const { return (int)(rf[0][0x18] & 0xff); }
    bool codeOk() const { const int n = (int)(yvak_rtl8192eu_fw_end - yvak_rtl8192eu_fw) - 32; return !memcmp(code.data(), yvak_rtl8192eu_fw + 32, (size_t)n); }

    void read(int r, u8* out, int n) {
        if ((r & ~3) == 0x04) { set(4, silentPower ? 0 : (get(4) | 1u << 17) & ~(1u << 8)); }
        if ((r & ~3) == 0x80) {
            u32 v = get(0x80);
            if (codeOk() && !brokenFirmware) v |= 4;
            if (running) v |= 1u << 6;
            set(0x80, v);
        }
        if (r == 0x8a0 || r == 0x8a4 || r == 0x8b8 || r == 0x8bc) {   // ответ радио
            const int c = r & 4 ? 1 : 0;
            const u32 a = asked[c];
            u32 v = rf[c][a];
            if (a == 0x42) v = (v & ~0xfc1fu) | (u32)temperature << 10 | (u32)temperature;
            set(r, v & 0xfffff);
        }
        if (r == 0xeac) { set(r, 0); ++calibrations; }
        if (r == 0xe94 || r == 0xeb4) set(r, 0x100u << 16);
        if (r == 0xe9c || r == 0xebc) set(r, 0x3f8u << 16);
        if (r == 0xea4 || r == 0xec4) set(r, 0x104u << 16);
        if (r == 0xeac + 0) set(r, 0);
        memcpy(out, mem + r, (size_t)n);
    }
    void write(int r, const u8* d, int n) {
        const bool cpu = mem[3] & 4, edge = mem[0x827] & 0x80;
        if (r >= 0x1000 && r < 0x2000) { memcpy(&code[(size_t)((get(0x80) >> 16 & 7) * 4096 + (u32)r - 0x1000)], d, (size_t)n); return; }
        memcpy(mem + r, d, (size_t)n);
        if (r == 0x30 && n == 4) { const u32 a = get(0x30) >> 8 & 0x3ff; set(0x30, (get(0x30) & ~0xffu) | efuse[a & 511] | 1u << 31); }
        if ((r & ~3) == 0x224) set(0x224, get(0x224) & ~(1u << 16));
        // Адрес запоминается по фронту старшего бита, у второй антенны при самой записи.
        if (r == 0x824 && !edge && (mem[0x827] & 0x80)) asked[0] = get(0x824) >> 23 & 0xff;
        if (r == 0x82c && (mem[0x82f] & 0x80)) asked[1] = get(0x82c) >> 23 & 0xff;
        if (r == 0x840 || r == 0x844) rf[r == 0x844][get(r) >> 20 & 0xff] = get(r) & 0xfffff;
        if (!cpu && (mem[3] & 4) && codeOk() && !brokenFirmware && (mem[0x80] & 2)) running = true;
    }
    bool control(u8 type, u8 req, u16 at, void* data, u16 n) {
        ++controls; g_us += 100;
        if (gone) return false;
        CHECK(req == 5 && n && n <= 254);
        if (type == 0xc0) read(at, static_cast<u8*>(data), n);
        else { CHECK(type == 0x40); write(at, static_cast<u8*>(data), n); }
        return true;
    }
    bool send(const u8* p, int n) {
        if (gone) return false;
        if (!n) { ++empties; CHECK(lastSize % 512 == 0); return true; }
        CHECK(lastSize % 512 || lastSize == 0 || empties);
        lastSize = n; ++frames; empties = 0;
        u16 sum = 0; for (int i = 0; i < 32; i += 2) sum ^= (u16)(p[i] | p[i + 1] << 8);
        CHECK(sum == 0);
        const u32 d0 = get32(p), d1 = get32(p + 4), d2 = get32(p + 8), d4 = get32(p + 16);
        CHECK((d0 >> 16 & 255) == 40 && (int)(d0 & 0xffff) == n - 40 && d0 >> 31);
        CHECK(!(d1 >> 22 & 3));                                   // шифруем сами
        CHECK((mem[0x100] & 0xc0) == 0xc0);                       // приём и передача включены
        if (mem[0x522]) return true;                              // очереди остановлены
        const Bytes f(p + 40, p + n);
        const bool miss = lost > 0 && lost--;
        if (d2 & 0x80000) {
            const u8 report[] = { 3, 0, (u8)(miss ? 0x80 : 0), 0, (u8)(retries > 0 && retries-- ? 4 : 0), 0, 0, 0, 0, 0 };
            push(Bytes(report, report + sizeof report), 0, 0x10000000, 0);
        }
        if (!miss && onAir && channel() == ap.channel) onAir(f, (int)(d4 & 0x7f));
        return true;
    }
    void push(const Bytes& f, u32 flags, u32 d2, int info, int rate = 11, int shift = 0) {
        Bytes h((size_t)(24 + info + shift), 0);
        const u32 d0 = (u32)f.size() | (u32)(info / 8) << 16 | (u32)shift << 24 | (info ? 1u << 26 : 0) | flags;
        for (int i = 0; i < 4; ++i) { h[(size_t)i] = (u8)(d0 >> (8 * i)); h[(size_t)i + 8] = (u8)(d2 >> (8 * i)); }
        h[12] = (u8)rate;
        if (info) { h[24 + 4] = 60 << 1; h[24 + 5] = 3 << 5 | 10; }
        while (pipe.size() % 8) pipe.push_back(0);
        pipe.insert(pipe.end(), h.begin(), h.end()); pipe.insert(pipe.end(), f.begin(), f.end());
        if (pipe.size() > 6000) flush();
    }
    void hear(const Bytes& f, u32 flags = 0) {
        const u32 rcr = get(0x608);
        if (!rcr || !running) return;
        if (!(f[4] & 1) && memcmp(&f[4], mem + 0x610, 6)) return;
        if ((rcr & 0xc0) && memcmp(&f[(f[0] & 0xc) == 8 ? 10 : 16], mem + 0x618, 6)) return;
        push(f, flags, 0, 32, rand() % 12, rand() % 3);
    }
    void flush() { if (pipe.empty()) return; Bytes p; p.swap(pipe); rtl8192eu::receive(p.data(), (int)p.size()); }
};
static Chip* chip = new Chip;

static bool ctl(void*, u8 t, u8 r, u16 v, u16 i, void* d, u16 n) { CHECK(!i); return chip->control(t, r, v, d, n); }
static bool out(void*, const u8* d, int n) { return chip->send(d, n); }
static void turn(int ms) {
    for (int i = 0; i < ms; ++i) {
        g_us += 1000;
        if (i % 100 == 0 && chip->channel() == ap.channel) ap.beacon();
        chip->flush(); rtl8192eu::service();
    }
}
static bool until(std::function<bool()> done, int ms) { while (ms-- > 0 && !done()) turn(1); return done(); }
static bool join(const char* pass) {
    wifi::Ap a = g_aps[ap.ssid]; u8 pmk[32]; wpa::pmk(pass, (const u8*)a.ssid, (int)strlen(a.ssid), pmk);
    g_state = 0;
    return g_drv.connect && g_drv.connect(a, pmk) && until([] { return g_state == wifi::ST_CONNECTED || g_state == wifi::ST_FAILED; }, 20000) && g_state == wifi::ST_CONNECTED;
}
static Bytes frame(int seq, int size) { Bytes e(14 + (size_t)size); memcpy(&e[0], "\x02\x11\x22\x33\x44\x55", 6); e[12] = 8; for (int i = 0; i < size; ++i) e[14 + (size_t)i] = (u8)(seq + i * 3); return e; }

// Память карты: блоки по 8 байт, у дальних длинный заголовок.
static void burn(const u8 mac[6]) {
    memset(chip->efuse, 0xff, sizeof chip->efuse);
    size_t at = 0;
    auto block = [&](int n, const u8 d[8]) {
        if (n < 15) chip->efuse[at++] = (u8)(n << 4);
        else { chip->efuse[at++] = (u8)((n & 7) << 5 | 0x0f); chip->efuse[at++] = (u8)((n >> 3) << 4); }
        memcpy(chip->efuse + at, d, 8); at += 8;
    };
    u8 image[256]; memset(image, 0x24, sizeof image);
    image[0xb9] = 0x21;                                           // кварц
    memcpy(image + 0xd7, mac, 6);
    for (int n : { 2, 3, 4, 7, 8, 23, 26, 27 }) block(n, image + n * 8);
}

int main() {
    static const u8 MAC[6] = { 0x50, 0x3e, 0xaa, 0x10, 0x20, 0x30 };
    const usbwifi::Transport io = { nullptr, ctl, out };
    ap.air = [](const Bytes& f) { chip->hear(f); };
    auto fresh = [] { delete chip; chip = new Chip; burn(MAC); chip->onAir = [](const Bytes& f, int r) { ap.hear(f, r); }; };
    CHECK(rtl8192eu::match(0x2357, 0x0107) && !rtl8192eu::match(0x148f, 0x3070));

    // Неисправные чипы: отказ с причиной, без зависания.
    fresh(); memset(chip->efuse, 0xff, 512); CHECK(!rtl8192eu::attach(io)); CHECK(!strcmp(rtl8192eu::status(), "Память карты не читается"));
    fresh(); chip->silentPower = true; CHECK(!rtl8192eu::attach(io)); CHECK(!strcmp(rtl8192eu::status(), "Чип не включился"));
    fresh(); chip->brokenFirmware = true; CHECK(!rtl8192eu::attach(io)); CHECK(!strcmp(rtl8192eu::status(), "Прошивка не запустилась"));
    fresh(); chip->gone = true; CHECK(!rtl8192eu::attach(io)); CHECK(!g_if);

    fresh(); g_log.clear();
    CHECK(rtl8192eu::attach(io));
    printf("%s", g_log.c_str());
    if (!g_if) return 1;
    CHECK(!memcmp(g_if->mac, MAC, 6) && !memcmp(chip->mem + 0x610, MAC, 6));
    CHECK(chip->codeOk() && chip->running && g_log.find("калибровка есть") != std::string::npos);
    CHECK(chip->channel() == 1 && (chip->rf[1][0x18] & 0xff) == 1);
    const int setup = chip->controls;

    CHECK(g_drv.scan()); CHECK(until([] { return g_scanDone; }, 8000));
    CHECK(g_aps.count("Ывак") && g_aps["Ывак"].channel == 6 && g_aps["Ывак"].wpa2);
    CHECK(g_aps["Ывак"].rssi < -10 && g_aps["Ывак"].rssi > -90);
    CHECK(!join("не тот пароль")); CHECK(g_error == "Точка не приняла пароль");
    chip->lost = 2;
    CHECK(join("пароль123")); CHECK(ap.keyed && ap.m4 == 1);
    CHECK(!memcmp(chip->mem + 0x618, ap.bssid, 6) && (chip->mem[0x102] & 3) == 2 && (chip->get(0x608) & 0xc0) == 0xc0);

    // Туда: размеры, среди которых есть ровно кратные пакету USB.
    ap.got.clear();
    std::vector<Bytes> sent;
    for (int i = 0; i < 60; ++i) { Bytes e = frame(i, 890 + i); CHECK(g_if->send(g_if, e.data(), (int)e.size())); sent.push_back(e); }
    turn(60);
    CHECK(ap.got.size() == 60);
    for (size_t i = 0; i < ap.got.size(); ++i) { Bytes e = sent[i]; e.erase(e.begin(), e.begin() + 14); CHECK(ap.got[i] == e); }
    // Обратно: обычный, QoS, групповой, открытый, чужой.
    u8 buf[2000]; const u8 all[6] = { 255, 255, 255, 255, 255, 255 };
    auto take = [&] { turn(2); return g_if->poll(g_if, buf, sizeof buf); };
    Bytes body(1000); for (size_t i = 0; i < body.size(); ++i) body[i] = (u8)(i * 11);
    ap.data(ap.sta, body, 0x800, true); CHECK(take() == 1014 && !memcmp(buf + 14, body.data(), 1000));
    ap.data(ap.sta, body, 0x800, true, true); CHECK(take() == 1014 && !memcmp(buf + 14, body.data(), 1000));
    ap.data(all, body, 0x806, true); CHECK(take() == 1014 && buf[13] == 6);
    ap.data(ap.sta, body, 0x800, false); CHECK(take() == 0);
    // Несколько кадров в одной посылке USB.
    for (int i = 0; i < 5; ++i) ap.data(ap.sta, body, 0x800, true);
    turn(2); { int n = 0; while (g_if->poll(g_if, buf, sizeof buf) == 1014) ++n; CHECK(n == 5); }
    ap.rekey(); turn(3); CHECK(ap.m4 == 2); ap.data(all, body, 0x800, true); CHECK(take() == 1014);

    // Скорость: чистый эфир поднимает до 54 (индекс 11), повторы опускают.
    auto flood = [&](int rounds) { for (int k = 0; k < rounds; ++k) { for (int i = 0; i < 30; ++i) { Bytes e = frame(i, 300); g_if->send(g_if, e.data(), (int)e.size()); } turn(600); } };
    flood(24); ap.rates.clear(); flood(1); CHECK(ap.rates[11] == 30);
    chip->retries = 400; flood(6); ap.rates.clear(); flood(1); CHECK(ap.rates[11] == 0); chip->retries = 0;
    // Нагрев больше чем на градус: калибровка повторяется, связь цела, канал тот же.
    turn(45000); { const int was = chip->calibrations; chip->temperature = 26; turn(45000); CHECK(chip->calibrations > was); }
    CHECK(g_state == wifi::ST_CONNECTED && chip->channel() == 6);
    ap.deauth(); turn(2); CHECK(g_state == wifi::ST_FAILED); CHECK(join("пароль123"));
    CHECK(g_drv.setRadio(false)); turn(5); CHECK(!chip->get(0x608) && chip->mem[0x522]);
    CHECK(g_drv.setRadio(true)); turn(5); CHECK(g_drv.scan() && until([] { return g_scanDone; }, 8000)); CHECK(join("пароль123"));

    // Мусор: случайные посылки USB и испорченные кадры.
    srand(5);
    for (int k = 0; k < 40000; ++k) {
        Bytes p((size_t)(rand() % 400)); for (u8& b : p) b = (u8)rand();
        if (p.size() > 60 && k % 2) { const int n = rand() % 300; p[0] = (u8)n; p[1] = (u8)(n >> 8 & 0x3f); p[2] = (u8)(rand() % 5); p[3] = 4; p[11] = (u8)(rand() % 4 ? 0 : 0x10); p[24] = 3; }
        rtl8192eu::receive(p.data(), (int)p.size());
        if (k % 16 == 0) turn(1);
    }
    turn(5); while (g_if && g_if->poll(g_if, buf, sizeof buf)) {}
    if (g_state != wifi::ST_CONNECTED) CHECK(join("пароль123"));

    // Выдернули посреди работы и воткнули снова.
    chip->gone = true; { Bytes e = frame(1, 100); g_if->send(g_if, e.data(), (int)e.size()); } turn(1500);
    CHECK(!g_drv.scan && !g_if);
    rtl8192eu::detach();
    fresh(); CHECK(rtl8192eu::attach(io)); CHECK(g_drv.scan && g_drv.scan() && until([] { return g_scanDone; }, 8000)); CHECK(join("пароль123"));
    rtl8192eu::detach(); CHECK(!g_if);
    printf("обращений при запуске %d, кадров отдано %d\n", setup, chip->frames);
    printf(bad ? "rtl8192eu: провалов %d\n" : "rtl8192eu: всё сошлось\n", bad);
    delete chip;
    return bad != 0;
}
