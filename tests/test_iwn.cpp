// Драйвер Intel WiFi Link 5100 на хосте: поддельный чип и поддельная точка доступа с WPA2.
// Чип сам читает кольца из "физической" памяти, сверяет загруженную прошивку побайтно, требует
// калибровки перед рабочей прошивкой и падает на командах, которых настоящий не поймёт.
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
#include "net/iwn_chip.hpp"
#include "net/iwn_reg.hpp"
using namespace yvak;
using namespace yvak::net;
using namespace yvak::net::iwn::reg;
extern "C" const u8 yvak_iwn5000_fw[], yvak_iwn5000_fw_end[];

static int bad = 0;
#define CHECK(x) do { if (!(x)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #x); ++bad; } } while (0)
typedef std::vector<u8> Bytes;

// ---------------- Ядро понарошку ----------------
static u64 g_us = 1000000;
static std::string g_log, g_error;
static int g_state = 0;
static std::map<std::string, wifi::Ap> g_aps;
static bool g_scanDone = false;
namespace yvak::net {
u64 nowMs() { g_us += 5; return g_us / 1000; }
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
namespace yvak::klog { void f(const char* f, ...) { char b[512]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); g_log += b; } }

#include "wifi_ap.hpp"

// ---------------- Память выше 4 ГБ: чип обязан получить старшие биты адреса ----------------
constexpr u64 PHYS = 0x340000000ull;
constexpr size_t ARENA = 4 << 20;
static u8* arena = static_cast<u8*>(aligned_alloc(4096, ARENA));
static size_t arenaUsed = 0;
static u8* at(u64 phys, size_t n) {
    const bool ok = phys >= PHYS && phys + n <= PHYS + arenaUsed;
    CHECK(ok);
    static u8 trash[65536];
    return ok ? arena + (phys - PHYS) : trash;
}

// ---------------- Чип ----------------
struct Chip {
    enum Mode { OFF, INIT, MAIN } mode = OFF;
    std::map<u32, u32> r, inner, sram;
    Bytes text = Bytes(256 * 1024), data = Bytes(80 * 1024);
    u16 rom[2048] = {};
    u32 type = IWN_HW_REV_TYPE_5100;
    bool rfOn = true, deadFirmware = false, noCalibration = false, muteTx = false, gone = false, passive = true, heardAp = false;
    int retries = 0, lost = 0, frames = 0, boots = 0, inits = 0, rxPut = 0, cmdAt = 0, dataAt = 0, ledOn = 0, gains = 0, senses = 0, lastPlcp = 0;
    u32 calibrationsBack = 0;
    std::vector<int> commands;
    iwn_rxon rxon{};
    bool bss = false, broadcast = false, timing = false;
    iwn_cmd_link_quality lq[16] = {};
    std::function<void(const Bytes&, int)> onAir;

    u32 read(u32 a) {
        if (gone) return 0xffffffff;
        switch (a) {
        case IWN_HW_REV: return type << 4;
        case IWN_GP_CNTRL: {
            u32 v = r[a] & ~(u32)(IWN_GP_CNTRL_MAC_ACCESS_ENA | IWN_GP_CNTRL_RFKILL);
            if (v & IWN_GP_CNTRL_INIT_DONE) v |= IWN_GP_CNTRL_MAC_CLOCK_READY;
            return v | (rfOn ? (u32)IWN_GP_CNTRL_RFKILL : 0);
        }
        case IWN_EEPROM: return (u32)rom[(r[a] >> 2) & 2047] << 16 | IWN_EEPROM_READ_VALID;
        case IWN_EEPROM_GP: return 1;
        case IWN_RESET: return r[a] & IWN_RESET_STOP_MASTER ? r[a] | IWN_RESET_MASTER_DISABLED : r[a];
        case IWN_FH_TX_STATUS: return 0xffffffff;
        case IWN_FH_RX_STATUS: return IWN_FH_RX_STATUS_IDLE;
        case IWN_PRPH_RDATA: CHECK(locked()); return inner[r[IWN_PRPH_RADDR] & 0xffffff];
        case IWN_MEM_RDATA: return sram[r[IWN_MEM_RADDR]];
        }
        return r[a];
    }
    bool locked() { return (r[IWN_GP_CNTRL] & IWN_GP_CNTRL_MAC_ACCESS_REQ) && (r[IWN_GP_CNTRL] & IWN_GP_CNTRL_INIT_DONE); }
    void write(u32 a, u32 v) {
        if (gone) return;
        if (a == IWN_INT || a == IWN_FH_INT) { r[a] &= ~v; return; }
        r[a] = v;
        if (a == IWN_PRPH_WDATA) inner[r[IWN_PRPH_WADDR] & 0xffffff] = v;
        if (a == IWN_MEM_WDATA) { CHECK(locked()); sram[r[IWN_MEM_WADDR]] = v; }
        if (a == IWN_FH_TX_CONFIG(IWN_SRVC_DMACHNL) && v & IWN_FH_TX_CONFIG_DMA_ENA) load();
        if (a == IWN_RESET && v == 0) boot();
        if (a == IWN_RESET && v & (IWN_RESET_NEVO | IWN_RESET_SW)) mode = OFF;
        if (a == IWN_HBUS_TARG_WRPTR && mode != OFF) {
            if (v >> 8 == 4) { while (cmdAt != (int)(v & 255)) { command(cmdAt); cmdAt = (cmdAt + 1) & 255; } }
            else if (v >> 8 == 0) { while (dataAt != (int)(v & 255)) { frame(dataAt); dataAt = (dataAt + 1) & 255; } }
            else CHECK((v & 255) == 0);
        }
    }
    void raise(u32 bits) { CHECK(r[IWN_INT_MASK] & bits); r[IWN_INT] |= bits; }
    void die() { mode = OFF; raise(IWN_INT_SW_ERR); }
    void load() {
        const u32 to = r[IWN_FH_SRAM_ADDR(IWN_SRVC_DMACHNL)], c1 = r[IWN_FH_TFBD_CTRL1(IWN_SRVC_DMACHNL)];
        const u64 from = r[IWN_FH_TFBD_CTRL0(IWN_SRVC_DMACHNL)] | (u64)(c1 >> 28) << 32;
        const u32 n = c1 & 0xfffffff;
        Bytes& b = to >= IWN_FW_DATA_BASE ? data : text;
        CHECK(n <= b.size());
        if (n <= b.size()) memcpy(b.data(), at(from, n), n);
        raise(IWN_INT_FH_TX);
    }
    // Куски прошивки ищем в файле сами, без разбора из драйвера.
    bool holds(int kind) const {
        const u8* f = yvak_iwn5000_fw;
        for (size_t i = 88; f + i + 8 <= yvak_iwn5000_fw_end;) {
            const int t = f[i] | f[i + 1] << 8; const u32 n = f[i + 4] | f[i + 5] << 8 | (u32)f[i + 6] << 16;
            if (t == kind) return !memcmp(kind & 1 ? text.data() : data.data(), f + i + 8, n);
            i += 8 + ((n + 3) & ~3u);
        }
        return false;
    }
    void boot() {
        ++boots; cmdAt = dataAt = rxPut = 0; bss = broadcast = timing = false; calibrationsBack = 0; heardAp = false;
        if (holds(IWN_FW_TLV_INIT_TEXT) && holds(IWN_FW_TLV_INIT_DATA)) { mode = INIT; ++inits; }
        else if (holds(IWN_FW_TLV_MAIN_TEXT) && holds(IWN_FW_TLV_MAIN_DATA)) mode = MAIN;
        else CHECK(!"прошивка загружена неверно");
        CHECK(r[IWN_FH_RX_CONFIG] & IWN_FH_RX_CONFIG_ENA);
        if (deadFirmware) return;
        inner[IWN_SCHED_SRAM_ADDR & 0xffffff] = 0x800000;
        iwn_ucode_info u{}; u.valid = 1; u.subtype = mode == INIT ? IWN_UCODE_INIT : IWN_UCODE_RUNTIME;
        notify(IWN_UC_READY, &u, sizeof u);
    }
    void notify(int type, const void* body, size_t n, int qid = 0x80, int idx = 0) {
        if (!(r[IWN_FH_RX_CONFIG] & IWN_FH_RX_CONFIG_ENA)) return;
        const u64 ring = (u64)r[IWN_FH_RX_BASE] << 8, status = (u64)r[IWN_FH_STATUS_WPTR] << 4;
        u32 slot; memcpy(&slot, at(ring + (u64)rxPut * 4, 4), 4);
        Bytes b(8 + n); const u32 len = (u32)n + 4;
        memcpy(&b[0], &len, 4); b[4] = (u8)type; b[6] = (u8)idx; b[7] = (u8)qid; if (n) memcpy(&b[8], body, n);
        CHECK(b.size() <= 4096);
        memcpy(at((u64)slot << 8, b.size()), b.data(), b.size());
        rxPut = (rxPut + 1) % 64;
        const u16 closed = (u16)rxPut; memcpy(at(status, 2), &closed, 2);
        r[IWN_INT] |= IWN_INT_FH_RX;
    }
    Bytes gather(int queue, int idx, std::vector<int>* sizes = nullptr) {
        const u64 ring = (u64)r[IWN_FH_CBBC_QUEUE(queue)] << 8;
        iwn_tx_desc d; memcpy(&d, at(ring + (u64)idx * 128, 128), 128);
        CHECK(d.nsegs >= 1 && d.nsegs <= 2);
        Bytes out;
        for (int i = 0; i < d.nsegs && i < 2; ++i) {
            const u64 p = d.segs[i].addr | (u64)(d.segs[i].len & 15) << 32; const size_t n = d.segs[i].len >> 4;
            const u8* s = at(p, n); out.insert(out.end(), s, s + n);
            if (sizes) sizes->push_back((int)n);
        }
        return out;
    }
    u16 scheduled(int queue, int idx) {
        const u8* s = at((u64)inner[IWN5000_SCHED_DRAM_ADDR & 0xffffff] << 10, IWN5000_SCHEDSZ);
        u16 v, twin; memcpy(&v, s + (queue * 320 + idx) * 2, 2);
        if (idx < 64) { memcpy(&twin, s + (queue * 320 + 256 + idx) * 2, 2); CHECK(twin == v); }
        return v;
    }
    void command(int idx) {
        Bytes c = gather(4, idx);
        CHECK(c.size() >= 4 && c[2] == idx && c[3] == 4 && scheduled(4, idx) == 8);
        const int code = c[0]; const u8* b = c.data() + 4; const size_t n = c.size() - 4;
        commands.push_back(code);
        auto want = [&](size_t size) { CHECK(n == size); return n == size; };
        u8 answer[4] = { 1, 0, 0, 0 };
        if (mode == INIT && code != IWN5000_CMD_WIMAX_COEX && code != IWN_CMD_PHY_CALIB && code != IWN5000_CMD_CALIB_CONFIG) { CHECK(!"команда до рабочей прошивки"); die(); return; }
        switch (code) {
        case IWN5000_CMD_WIMAX_COEX: want(68); break;
        case IWN_CMD_PHY_CALIB:
            if (b[0] == IWN5000_PHY_CALIB_CRYSTAL) { CHECK(b[4] == 0x5a && b[5] == 0x3c); }
            else if (b[0] == IWN5000_PHY_CALIB_NOISE_GAIN) { ++gains; CHECK(b[4] == 0 && b[5] == (4 | 3) && b[6] == 0); }
            else if (b[0] != IWN5000_PHY_CALIB_RESET_NOISE_GAIN) { CHECK(n == 200u + b[0]); for (size_t i = 4; i < n; ++i) CHECK(b[i] == (u8)(i * b[0])); calibrationsBack |= 1u << b[0]; }
            break;
        case IWN5000_CMD_CALIB_CONFIG:
            CHECK(mode == INIT); want(sizeof(iwn5000_calib_config));
            notify(code, answer, 4, 4, idx);
            if (!noCalibration) {
                const int kinds[] = { 8, 9, 11, 17, 16 };
                for (int k : kinds) { Bytes x(200 + (size_t)k); for (size_t i = 0; i < x.size(); ++i) x[i] = (u8)(i * (size_t)k); x[0] = (u8)k; notify(IWN5000_CALIBRATION_RESULT, x.data(), x.size()); }
                notify(IWN5000_CALIBRATION_DONE, answer, 4);
            }
            return;
        case IWN5000_CMD_TX_ANT_CONFIG: CHECK(want(4) && b[0] == (type == IWN_HW_REV_TYPE_5100 ? 2 : 7)); break;
        case IWN_CMD_RXON:
            if (!want(sizeof rxon)) { die(); return; }
            CHECK(calibrationsBack == (1u << 9 | 1u << 11 | 1u << 17 | 1u << 16));
            memcpy(&rxon, b, sizeof rxon);
            CHECK(!memcmp(rxon.myaddr, "\x00\x21\x5c\x01\x02\x03", 6) && rxon.mode == IWN_MODE_STA);
            CHECK(((rxon.flags & IWN_RXON_24GHZ) != 0) == (rxon.chan <= 14) && (rxon.cck_mask != 0) == (rxon.chan <= 14));
            if (!rxon.associd) { bss = broadcast = false; heardAp = false; } else CHECK(timing);
            timing = false;
            break;
        case IWN_CMD_ADD_NODE: {
            if (!want(sizeof(iwn_node_info))) break;
            if (b[12] == 15) { CHECK(!memcmp(b + 4, "\xff\xff\xff\xff\xff\xff", 6)); broadcast = true; }
            else { CHECK(b[12] == 0 && !memcmp(b + 4, rxon.bssid, 6) && rxon.associd); bss = true; }
            break;
        }
        case IWN_CMD_LINK_QUALITY: { iwn_cmd_link_quality q; if (!want(sizeof q)) break; memcpy(&q, b, sizeof q); CHECK(q.id == 15 ? broadcast : bss); lq[q.id & 15] = q; break; }
        case IWN_CMD_TIMING: { iwn_cmd_timing t; if (!want(sizeof t)) break; memcpy(&t, b, sizeof t); CHECK(t.bintval == 100 && t.binitval && t.binitval <= 102400); timing = true; break; }
        case IWN_CMD_TXPOWER_DBM: CHECK(want(4) && b[0] == 32); break;
        case IWN_CMD_BT_COEX: want(12); break;
        case IWN_CMD_SET_CRITICAL_TEMP: CHECK(want(12) && b[8] == 110); break;
        case IWN_CMD_SET_POWER_MODE: want(sizeof(iwn_pmgt_cmd)); break;
        case IWN_CMD_SET_SENSITIVITY: ++senses; CHECK(n == sizeof(iwn_sensitivity_cmd) || n == sizeof(iwn_enhanced_sensitivity_cmd)); break;
        case IWN_CMD_GET_STATISTICS: { iwn_stats s{}; notify(IWN_RX_STATISTICS, &s, sizeof s, 4, idx); return; }
        case IWN_CMD_SET_LED: ledOn = b[6]; break;
        default: printf("неизвестная команда %d\n", code); CHECK(!"команда"); die(); return;
        }
        notify(code, answer, 4, 4, idx);
    }
    void frame(int idx) {
        std::vector<int> sizes;
        Bytes c = gather(0, idx, &sizes);
        CHECK(c.size() > 60 && c[0] == IWN_CMD_TX_DATA && c[2] == idx && c[3] == 0);
        iwn_cmd_data t; memcpy(&t, &c[4], sizeof t);
        const u8* h = &c[4 + sizeof t];
        const int header = (h[0] & 0x8c) == 0x88 ? 26 : 24;
        CHECK(sizes[0] % 4 == 0 && sizes[0] == 4 + (int)sizeof t + header + (header & 2));
        Bytes f(h, h + header); f.insert(f.end(), c.begin() + sizes[0], c.end());
        CHECK(f.size() == t.len && t.security == 0 && scheduled(0, idx) == (t.id << 12 | (t.len + 8)));
        CHECK(t.id == 15 ? broadcast : bss);
        ++frames;
        if (muteTx) return;
        const bool linked = t.flags & IWN_TX_LINKQ;
        lastPlcp = linked ? lq[t.id & 15].retry[t.linkq].plcp : t.plcp;
        CHECK((linked ? lq[t.id & 15].retry[0].rflags : t.rflags) >> 6);          // антенна названа
        const bool miss = lost > 0 && lost--, deaf = passive && !heardAp;
        iwn5000_tx_stat s{};
        s.nframes = 1; s.ackfailcnt = (u8)(retries > 0 && retries-- ? 3 : 0);
        s.stat.status = deaf ? IWN_TX_STATUS_FAIL_PASSIVE_NO_RX : miss ? IWN_TX_STATUS_FAIL_LONG_LIMIT : IWN_TX_STATUS_SUCCESS;
        notify(IWN_TX_DONE, &s, sizeof s, 0, idx);
        if (!miss && !deaf && onAir && rxon.chan == ap.channel) onAir(f, lastPlcp);
    }
    void hear(const Bytes& f, bool broken = false) {
        if (mode != MAIN || !rxon.chan || rxon.chan != ap.channel) return;
        if (f[0] == 0x80) heardAp = true;
        if (!(f[4] & 1) && memcmp(&f[4], rxon.myaddr, 6)) return;
        if (f[0] == 0x80 && !rxon.associd && !(rxon.filter & IWN_FILTER_BEACON)) return;
        iwn_rx_stat s{}; s.cfg_phy_len = 20; s.chan = rxon.chan;
        iwn5000_rx_phystat p{}; p.agc = 40 << 9; p.rssi[0] = 25; p.rssi[1] = 30; memcpy(s.phybuf, &p, sizeof p);
        notify(IWN_RX_PHY, &s, sizeof s);
        Bytes b(4); b[0] = (u8)f.size(); b[1] = (u8)(f.size() >> 8); b.insert(b.end(), f.begin(), f.end());
        const u32 flags = broken ? 2 : 3; for (int i = 0; i < 4; ++i) b.push_back((u8)(flags >> (8 * i)));
        notify(IWN_MPDU_RX_DONE, b.data(), b.size());
        if (f[0] == 0x80 && rxon.associd) {
            static u32 falses = 0;
            iwn_stats st{}; st.rx.general.flags = 1; st.rx.general.load = 100000; st.general.temp = 41;
            for (int i = 0; i < 3; ++i) { st.rx.general.noise[i] = i == 1 ? 40 + 60 : 40; st.rx.general.rssi[i] = i < 2 ? 60 : 10; st.rx.general.energy[i] = 100; }
            falses += (u32)(rand() % 60); st.rx.cck.fa = falses; st.rx.ofdm.fa = falses / 2;
            notify(IWN_BEACON_STATISTICS, &st, sizeof st);
        }
    }
};
static Chip* chip = new Chip;
static Station station;

static u32 rd(u32 a) { CHECK(a < 0x2000 && a % 4 == 0); return chip->read(a); }
static void wr(u32 a, u32 v) { CHECK(a < 0x2000 && a % 4 == 0); chip->write(a, v); }
static void* dma(int n, u64& p) { p = PHYS + arenaUsed; u8* v = arena + arenaUsed; arenaUsed += ((size_t)n + 4095) & ~4095ull; CHECK(arenaUsed <= ARENA); memset(v, 0, (size_t)n); return v; }
static u64 lastBeacon = 0;
static void beacons() { if (g_us - lastBeacon >= 102400) { lastBeacon = g_us; ap.beacon(); } }
static void delay(int us) { g_us += (u64)us; beacons(); }
static void heard(u8* f, int n, int dbm) { station.heard(f, n, dbm); }
static int crashes = 0;
static void turn(int ms) {
    for (int i = 0; i < ms; ++i) {
        g_us += 1000; beacons();
        iwn::receive(heard, 64);
        station.service();
        if (!iwn::service()) { ++crashes; iwn::stopChip(); station.down("упала"); }
    }
}
static bool until(std::function<bool()> done, int ms) { while (ms-- > 0 && !done()) turn(1); return done(); }
static bool scan() { if (station.linked()) { station.disconnect(); turn(3); } g_scanDone = false; return station.scan() && until([] { return g_scanDone; }, 20000); }
static bool join(const char* pass) {
    wifi::Ap a = g_aps[ap.ssid]; u8 pmk[32]; wpa::pmk(pass, (const u8*)a.ssid, (int)strlen(a.ssid), pmk);
    g_state = 0;
    return station.connect(a, pmk) && until([] { return g_state == wifi::ST_CONNECTED || g_state == wifi::ST_FAILED; }, 20000) && g_state == wifi::ST_CONNECTED;
}
static Bytes frame(int seq, int size) { Bytes e(14 + (size_t)size); memcpy(&e[0], "\x02\x11\x22\x33\x44\x55", 6); e[12] = 8; for (int i = 0; i < size; ++i) e[14 + (size_t)i] = (u8)(seq + i * 3); return e; }

static void burn(Chip& c) {
    u16* m = c.rom;
    m[0x15] = 0x2100; m[0x16] = 0x015c; m[0x17] = 0x0302;
    m[0x48] = 0x7710; m[0x66] = 0x100; m[0x67] = 0x200;
    const int band[] = { 0x04, 0x13, 0x21, 0x2e, 0x3a };
    for (int i = 0; i < 13; ++i) m[0x100 + band[0] + i] = 0x0f01 | (i < 11 ? 8 : 0);
    m[0x100 + band[1]] = 0x0f01;                                  // 4,9 ГГц брать нельзя
    for (int i = 0; i < 12; ++i) if (i % 2 || i > 7) m[0x100 + band[2] + i] = 0x0f01;
    m[0x200 + 0x128] = 0x005a; m[0x200 + 0x129] = 0x003c;
}

int main() {
    iwn::Bus bus; bus.read = rd; bus.write = wr; bus.dma = dma; bus.delay = delay;
    const u8* fw = yvak_iwn5000_fw; const int fwSize = (int)(yvak_iwn5000_fw_end - yvak_iwn5000_fw);
    ap.air = [](const Bytes& f) { chip->hear(f); };
    auto fresh = [] { iwn::stopChip(); delete chip; chip = new Chip; burn(*chip); chip->onAir = [](const Bytes& f, int p) { ap.hear(f, p); }; };
    u8* mac = station.netif().mac;

    // Неисправности: отказ с причиной и без зависания.
    fresh(); chip->gone = true; CHECK(!iwn::attach(bus, fw, fwSize, mac) && !strcmp(iwn::error(), "карта не отвечает"));
    fresh(); chip->type = IWN_HW_REV_TYPE_6005; CHECK(!iwn::attach(bus, fw, fwSize, mac));
    fresh(); CHECK(!iwn::attach(bus, fw, fwSize / 2, mac) && !strcmp(iwn::error(), "файл прошивки испорчен"));
    fresh(); chip->deadFirmware = true; CHECK(iwn::attach(bus, fw, fwSize, mac)); CHECK(!iwn::startChip() && !strcmp(iwn::error(), "прошивка не запустилась"));
    fresh(); chip->noCalibration = true; CHECK(iwn::attach(bus, fw, fwSize, mac)); CHECK(!iwn::startChip() && !strcmp(iwn::error(), "калибровка не закончилась"));
    fresh(); chip->rfOn = false; CHECK(iwn::attach(bus, fw, fwSize, mac)); CHECK(!iwn::radioAllowed() && !iwn::startChip());
    chip->rfOn = true; CHECK(iwn::startChip());                  // включили переключателем

    fresh(); chip->type = IWN_HW_REV_TYPE_5300; CHECK(iwn::attach(bus, fw, fwSize, mac) && iwn::startChip() && strstr(iwn::model(), "5300"));

    fresh();
    CHECK(iwn::attach(bus, fw, fwSize, mac)); CHECK(!memcmp(mac, "\x00\x21\x5c\x01\x02\x03", 6) && iwn::has5GHz());
    CHECK(iwn::startChip()); CHECK(chip->boots == 2 && chip->inits == 1);
    station.begin(iwn::radio());
    CHECK(iwn::radio().channelCount == 13 + 8);
    CHECK(scan()); CHECK(g_aps.count("Ывак") && g_aps["Ывак"].wpa2 && g_aps["Ывак"].channel == 6 && g_aps["Ывак"].rssi == 30 - 40 - 44);
    CHECK(!join("не тот пароль")); CHECK(g_error == "Точка не приняла пароль");
    chip->lost = 1;
    CHECK(join("пароль123")); CHECK(ap.keyed && chip->rxon.associd == 5 && chip->bss && chip->ledOn == 1);

    ap.got.clear();
    std::vector<Bytes> sent;
    for (int i = 0; i < 600; ++i) { Bytes e = frame(i, 40 + i * 2); CHECK(station.send(e.data(), (int)e.size())); sent.push_back(e); if (i % 40 == 39) turn(20); }
    turn(50);
    CHECK(ap.got.size() == 600);                                  // кольцо на 256 мест обошли дважды
    for (size_t i = 0; i < ap.got.size(); ++i) { Bytes e = sent[i]; e.erase(e.begin(), e.begin() + 14); CHECK(ap.got[i] == e); }
    u8 buf[2000]; const u8 all[6] = { 255, 255, 255, 255, 255, 255 };
    auto take = [&] { turn(2); return station.poll(buf, sizeof buf); };
    Bytes body(1000); for (size_t i = 0; i < body.size(); ++i) body[i] = (u8)(i * 11);
    ap.data(ap.sta, body, 0x800, true); CHECK(take() == 1014 && !memcmp(buf + 14, body.data(), 1000));
    ap.data(ap.sta, body, 0x800, true, true); CHECK(take() == 1014 && !memcmp(buf + 14, body.data(), 1000));
    ap.data(all, body, 0x806, true); CHECK(take() == 1014 && buf[13] == 6);
    ap.data(ap.sta, body, 0x800, false); CHECK(take() == 0);
    for (int k = 0; k < 20; ++k) { for (int i = 0; i < 20; ++i) ap.data(ap.sta, body, 0x800, true); turn(1); int n = 0; while (station.poll(buf, sizeof buf) == 1014) ++n; CHECK(n == 20); }
    ap.rekey(); turn(3); CHECK(ap.m4 == 2); ap.data(all, body, 0x800, true); CHECK(take() == 1014);

    // Выравнивание антенн после двадцати маяков и подстройка чувствительности.
    const int senses = chip->senses; turn(8000); CHECK(chip->gains >= 1 && chip->senses > senses && iwn::stats().noise == (40 + 100 + 40) / 3 - 107 && iwn::stats().celsius == 41);

    // Скорость: чистый эфир поднимает до 54 (код 3), повторы опускают.
    auto flood = [&](int rounds) { for (int k = 0; k < rounds; ++k) { for (int i = 0; i < 30; ++i) { Bytes e = frame(i, 300); station.send(e.data(), (int)e.size()); } turn(600); } };
    flood(24); ap.rates.clear(); flood(1); CHECK(ap.rates[3] == 30 && iwn::stats().mbps10 == 540);
    chip->retries = 400; flood(8); ap.rates.clear(); flood(1); CHECK(ap.rates[3] == 0); chip->retries = 0;

    ap.deauth(); turn(2); CHECK(g_state == wifi::ST_FAILED); CHECK(join("пароль123"));
    // Прошивка упала: карта поднимается заново и подключается.
    { const int boots = chip->boots, was = crashes; chip->die(); turn(5); CHECK(crashes == was + 1 && !iwn::running() && g_state == wifi::ST_FAILED);
      CHECK(scan() && join("пароль123")); CHECK(chip->boots == boots + 2 && iwn::stats().restarts == 1); }
    // Передача встала.
    { const int was = crashes; chip->muteTx = true; Bytes e = frame(1, 100); station.send(e.data(), (int)e.size()); turn(3000); CHECK(crashes > was); chip->muteTx = false; CHECK(scan() && join("пароль123")); }
    CHECK(station.setRadio(false)); turn(5); CHECK(!iwn::running() && chip->mode == Chip::OFF);
    CHECK(station.setRadio(true)); turn(5); CHECK(scan() && join("пароль123")); CHECK(chip->boots && chip->mode == Chip::MAIN);

    // 5 ГГц.
    ap.channel = 44; CHECK(scan()); CHECK(g_aps["Ывак"].channel == 44); CHECK(join("пароль123")); CHECK(chip->rxon.chan == 44 && !(chip->rxon.flags & IWN_RXON_24GHZ));
    ap.channel = 6; CHECK(scan() && join("пароль123"));

    // Мусор в кольце приёма: любые типы, длины и содержимое.
    srand(9);
    for (int k = 0; k < 60000; ++k) {
        static const int KINDS[] = { IWN_RX_PHY, IWN_MPDU_RX_DONE, IWN_TX_DONE, IWN_BEACON_STATISTICS, IWN_RX_STATISTICS, IWN5000_CALIBRATION_RESULT, 24, 200 };
        Bytes b((size_t)(rand() % 700)); for (u8& x : b) x = (u8)rand();
        if (b.size() > 60 && k % 3 == 0) { const int n = rand() % 700; b[0] = (u8)n; b[1] = (u8)(n >> 8); }
        chip->notify(KINDS[rand() % 8], b.data(), b.size(), rand() % 256, rand() % 256);
        if (k % 20 == 0) turn(1);
    }
    turn(5); while (station.poll(buf, sizeof buf)) {}
    CHECK(scan() && join("пароль123"));

    // Карта пропала с шины.
    chip->gone = true; turn(10); CHECK(!iwn::running());
    fresh(); CHECK(iwn::attach(bus, fw, fwSize, mac) && iwn::startChip()); CHECK(scan() && join("пароль123"));
    iwn::stopChip();
    printf("кадров передано %d, команд после запуска %zu\n", chip->frames, chip->commands.size());
    printf(bad ? "iwn: провалов %d\n" : "iwn: всё сошлось\n", bad);
    if (bad) printf("%s", g_log.c_str());
    delete chip; free(arena);
    return bad != 0;
}
