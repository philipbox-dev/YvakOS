// ЫвакОС - чип Intel WiFi Link 5100/5300 (802.11a/g, 2,4 и 5 ГГц).
//
// Последовательности по OpenBSD iwn(4) (Damien Bergamini, лицензия ISC). Прошивок две:
// первая только калибрует радио и отдаёт итог, вторая работает. Итог калибровки хранится и при
// следующих включениях первая не нужна.
//
// Прерываний нет, кольца опрашиваются. Ответы на команды ждём на месте, а кадры, пришедшие
// тем временем, складываются в очередь: Station нельзя звать изнутри самой себя.
// CCMP считает Station, ключи в чип не отдаются.
#include "iwn_chip.hpp"
#include "iwn_reg.hpp"
#include "../lib/klog.hpp"

namespace yvak::net::iwn {
using namespace reg;
namespace {
constexpr int CMD_QUEUE = 4, DATA_QUEUE = 0, SLOTS = 64, SLOT = 2048, PAYLOAD_AT = 128;
constexpr int COMMAND_MAX = 4000, CALIBRATIONS = 5, CALIBRATION_MAX = 2048;
constexpr int COMMAND_MS = 1000, ALIVE_MS = 1000, CALIBRATE_MS = 3000, LOAD_MS = 5000, HEAR_MS = 350;
constexpr int SETTLE_BEACONS = 20, RATE_MS = 500, STATISTICS_MS = 60000, STUCK_MS = 2000;
constexpr int DEFER = 64, FRAME_MAX = 2400, HEADER = 24, CHANNELS_MAX = 40;
constexpr u32 PENDING_ALL = 0xffffffff;
constexpr u8 LADDER_2G[] = { 0, 1, 2, 3, 6, 7, 8, 9, 10, 11 }, LADDER_5G[] = { 4, 5, 6, 7, 8, 9, 10, 11 };
constexpr int FIRST_STEP = 4;

struct Part { const u8* text = nullptr; const u8* data = nullptr; int textSize = 0, dataSize = 0; };
struct Dma { u8* v = nullptr; u64 p = 0; };
struct Deferred { int length = 0, dbm = 0; u8 data[FRAME_MAX]; };

Bus bus;
const char* fault = "не включали";
const char* name = "Intel WiFi Link 5000";
Stats counters;

// Из прошивки и памяти карты.
Part mainPart, initPart;
bool enhanced = false;
u8 resetGain = IWN5000_PHY_CALIB_RESET_NOISE_GAIN, noiseGain = IWN5000_PHY_CALIB_NOISE_GAIN;
u8 mac[6];
u32 crystal = 0;
u16 radioConfig = 0;
u8 txChains = 0, rxChains = 0;
u8 channels[CHANNELS_MAX];
int channelCount = 0;
bool fiveGHz = false;

// Память для чипа.
Dma rxDesc, rxStatus, rxBuffers, sched, warm, idleRing, dataRing, commandRing, slots, commandBuffer, firmwareBuffer;

bool up = false, calibrated = false, crashed = false, alive = false, loaded = false, calibrationDone = false, commandDone = false;
int rxAt = 0, dataAt = 0, dataTail = 0, commandAt = 0;
u64 sentAt = 0;
u8 calibration[CALIBRATIONS][CALIBRATION_MAX];
int calibrationSize[CALIBRATIONS];

iwn_rxon rxon;
u8 target[6];
bool associated = false, wantBeacon = false;
u64 beaconTime = 0;
u16 beaconInterval = 100;
iwn_rx_stat phy;
bool havePhy = false;

Deferred deferred[DEFER];
int deferHead = 0, deferCount = 0;

struct Rate { int step = FIRST_STEP, good = 0, need = 2; u32 sent = 0, retried = 0, lost = 0; u64 at = 0; } rate;
struct Sense {
    enum State { OFF, COLLECT, TUNE } state = OFF;
    u32 ofdmX1, ofdmMrcX1, ofdmX4, ofdmMrcX4, cckX4, cckMrcX4, energyCck;
    u32 badOfdm, falseOfdm, badCck, falseCck, noise[3], rssi[3], energies[10];
    u8 noises[20], noiseRef;
    int beacons, noiseAt, energyAt, quiet;
    bool wasNoisy;
} sense;
u64 statisticsAt = 0;

// ---------------- Регистры ----------------
u32 rd(u32 r) { return bus.read(r); }
void wr(u32 r, u32 v) { bus.write(r, v); }
void set(u32 r, u32 m) { wr(r, rd(r) | m); }
void clear(u32 r, u32 m) { wr(r, rd(r) & ~m); }
template <class F> bool until(F done, int tries, int us = 10) {
    for (int i = 0; i < tries; ++i) { if (done()) return true; bus.delay(us); }
    return done();
}
bool fail(const char* why) { fault = why; klog::f("iwn: %s\n", why); return false; }

bool lock() {
    set(IWN_GP_CNTRL, IWN_GP_CNTRL_MAC_ACCESS_REQ);
    return until([] { return (rd(IWN_GP_CNTRL) & (IWN_GP_CNTRL_MAC_ACCESS_ENA | IWN_GP_CNTRL_SLEEP)) == IWN_GP_CNTRL_MAC_ACCESS_ENA; }, 1000);
}
void unlock() { clear(IWN_GP_CNTRL, IWN_GP_CNTRL_MAC_ACCESS_REQ); }
u32 innerRead(u32 a) { wr(IWN_PRPH_RADDR, IWN_PRPH_DWORD | a); return rd(IWN_PRPH_RDATA); }
void innerWrite(u32 a, u32 v) { wr(IWN_PRPH_WADDR, IWN_PRPH_DWORD | a); wr(IWN_PRPH_WDATA, v); }
void memoryWrite(u32 a, u32 v) { wr(IWN_MEM_WADDR, a); wr(IWN_MEM_WDATA, v); }

// ---------------- Питание ----------------
bool clockReady() {
    set(IWN_GP_CNTRL, IWN_GP_CNTRL_INIT_DONE);
    return until([] { return rd(IWN_GP_CNTRL) & IWN_GP_CNTRL_MAC_CLOCK_READY; }, 2500);
}

bool powerUp() {
    set(IWN_GIO_CHICKEN, IWN_GIO_CHICKEN_DIS_L0S_TIMER);
    set(IWN_GIO_CHICKEN, IWN_GIO_CHICKEN_L1A_NO_L0S_RX);
    set(IWN_DBG_HPET_MEM, 0xffff0000);
    set(IWN_HW_IF_CONFIG, IWN_HW_IF_CONFIG_HAP_WAKE_L1A);
    if (bus.l1) set(IWN_GIO, IWN_GIO_L0S_ENA); else clear(IWN_GIO, IWN_GIO_L0S_ENA);
    set(IWN_ANA_PLL, IWN_ANA_PLL_INIT);
    if (!clockReady() || !lock()) return false;
    innerWrite(IWN_APMG_CLK_EN, IWN_APMG_CLK_CTRL_DMA_CLK_RQT);
    bus.delay(20);
    innerWrite(IWN_APMG_PCI_STT, innerRead(IWN_APMG_PCI_STT) | IWN_APMG_PCI_STT_L1A_DIS);
    unlock();
    return true;
}

void powerDown() {
    set(IWN_RESET, IWN_RESET_STOP_MASTER);
    until([] { return rd(IWN_RESET) & IWN_RESET_MASTER_DISABLED; }, 100);
    set(IWN_RESET, IWN_RESET_SW);
    bus.delay(10);
    clear(IWN_GP_CNTRL, IWN_GP_CNTRL_INIT_DONE);
}

// Карту мог держать процессор управления (AMT): забираем её себе.
bool takeOver() {
    auto ready = [] {
        set(IWN_HW_IF_CONFIG, IWN_HW_IF_CONFIG_NIC_READY);
        return until([] { return rd(IWN_HW_IF_CONFIG) & IWN_HW_IF_CONFIG_NIC_READY; }, 5);
    };
    if (ready()) return true;
    set(IWN_HW_IF_CONFIG, IWN_HW_IF_CONFIG_PREPARE);
    if (!until([] { return !(rd(IWN_HW_IF_CONFIG) & IWN_HW_IF_CONFIG_PREPARE_DONE); }, 15000)) return false;
    return ready();
}

// ---------------- Память карты ----------------
bool romRead(u32 at, void* out, int bytes) {
    u8* o = static_cast<u8*>(out);
    for (; bytes > 0; bytes -= 2, ++at) {
        wr(IWN_EEPROM, at << 2);
        u32 v = 0;
        if (!until([&] { v = rd(IWN_EEPROM); return v & IWN_EEPROM_READ_VALID; }, 20, 5)) return false;
        *o++ = (u8)(v >> 16);
        if (bytes > 1) *o++ = (u8)(v >> 24);
    }
    return true;
}

bool romChannels() {
    static constexpr u16 BANDS[] = { IWN5000_EEPROM_BAND1, IWN5000_EEPROM_BAND2, IWN5000_EEPROM_BAND3, IWN5000_EEPROM_BAND4, IWN5000_EEPROM_BAND5 };
    u16 base = 0;
    if (!romRead(IWN5000_EEPROM_REG, &base, 2)) return false;
    channelCount = 0; fiveGHz = false;
    for (int b = 0; b < 5; ++b) {
        const iwn_chan_band& band = iwn_bands[b];
        iwn_eeprom_chan c[IWN_MAX_CHAN_PER_BAND];
        if (!romRead((u32)base + BANDS[b], c, band.nchan * (int)sizeof c[0])) return false;
        for (int i = 0; i < band.nchan && channelCount < CHANNELS_MAX; ++i) {
            // Полоса 4,9 ГГц (вторая таблица) не нужна: там служебные каналы Японии.
            if (b == 1 || !(c[i].flags & IWN_EEPROM_CHAN_VALID) || band.chan[i] == 14) continue;
            channels[channelCount++] = band.chan[i];
            if (b) fiveGHz = true;
        }
    }
    return channelCount > 0;
}

bool romLoad() {
    if ((rd(IWN_EEPROM_GP) & 7) == 0) return false;
    bool mine = false;
    for (int i = 0; i < 100 && !mine; ++i) {
        set(IWN_HW_IF_CONFIG, IWN_HW_IF_CONFIG_EEPROM_LOCKED);
        mine = until([] { return rd(IWN_HW_IF_CONFIG) & IWN_HW_IF_CONFIG_EEPROM_LOCKED; }, 100);
    }
    if (!mine) return false;
    u16 base = 0;
    const bool ok = romRead(IWN_EEPROM_RFCFG, &radioConfig, 2) && romRead(IWN_EEPROM_MAC, mac, 6) && romChannels() &&
                    romRead(IWN5000_EEPROM_CAL, &base, 2) && romRead((u32)base + IWN5000_EEPROM_CRYSTAL, &crystal, 4);
    clear(IWN_HW_IF_CONFIG, IWN_HW_IF_CONFIG_EEPROM_LOCKED);
    return ok;
}

// ---------------- Прошивка: разбор файла ----------------
bool parseFirmware(const u8* f, int size) {
    iwn_fw_tlv_hdr h;
    if (size < (int)sizeof h) return false;
    memcpy(&h, f, sizeof h);
    if (h.zero || h.signature != IWN_FW_SIGNATURE) return false;
    const int alternative = h.altmask & 2 ? 1 : 0;
    for (int at = sizeof h; at + (int)sizeof(iwn_fw_tlv) <= size;) {
        iwn_fw_tlv t;
        memcpy(&t, f + at, sizeof t);
        at += sizeof t;
        if (t.len > (u32)(size - at)) return false;
        const u8* p = f + at;
        const int n = (int)t.len;
        at += (n + 3) & ~3;
        if (t.alt && t.alt != alternative) continue;
        if (t.type == IWN_FW_TLV_MAIN_TEXT) { mainPart.text = p; mainPart.textSize = n; }
        else if (t.type == IWN_FW_TLV_MAIN_DATA) { mainPart.data = p; mainPart.dataSize = n; }
        else if (t.type == IWN_FW_TLV_INIT_TEXT) { initPart.text = p; initPart.textSize = n; }
        else if (t.type == IWN_FW_TLV_INIT_DATA) { initPart.data = p; initPart.dataSize = n; }
        else if (t.type == IWN_FW_TLV_ENH_SENS && !n) enhanced = true;
        else if (t.type == IWN_FW_TLV_PHY_CALIB && n == 4 && !p[1] && !p[2] && !p[3] && p[0] <= IWN5000_PHY_CALIB_MAX) { resetGain = p[0]; noiseGain = (u8)(p[0] + 1); }
    }
    auto fits = [](const Part& p) { return p.text && p.data && p.textSize > 0 && p.dataSize > 0 && p.textSize <= IWN5000_FW_TEXT_MAXSZ && p.dataSize <= IWN5000_FW_DATA_MAXSZ; };
    return fits(mainPart) && fits(initPart);
}

// ---------------- Приём и уведомления ----------------
void defer(const u8* f, int n, int dbm) {
    if (deferCount == DEFER || n > FRAME_MAX) return;
    Deferred& d = deferred[(deferHead + deferCount++) % DEFER];
    memcpy(d.data, f, (usize)n); d.length = n; d.dbm = dbm;
}

void onFrame(const u8* body, int size) {
    if (!havePhy || size < 8) return;
    havePhy = false;
    const int n = body[0] | body[1] << 8;
    if (n + 8 > size || n < HEADER) return;
    const u8* f = body + 4;
    u32 flags;
    memcpy(&flags, f + n, 4);
    if ((flags & IWN_RX_NOERROR) != IWN_RX_NOERROR) { ++counters.bad; return; }
    if ((phy.chan & 0xff) != rxon.chan) return;          // услышан на прежнем канале, пока карта переходила
    ++counters.received;
    iwn5000_rx_phystat s;
    memcpy(&s, phy.phybuf, sizeof s);
    int best = 0;
    for (int i = 0; i < 3; ++i) if ((s.rssi[i] & 0xff) > best) best = s.rssi[i] & 0xff;
    if (f[0] == 0x80 && n >= 36 && !memcmp(f + 16, target, 6)) {     // часы точки нужны при подключении
        memcpy(&beaconTime, f + 24, 8);
        const u16 every = (u16)(f[32] | f[33] << 8);
        if (every) beaconInterval = every;
        wantBeacon = false;
    }
    defer(f, n, best - (int)(s.agc >> 9 & 0x7f) - IWN_RSSI_TO_DBM);
}

void onCalibration(const u8* body, int size) {
    if (size < 4 || size > CALIBRATION_MAX) return;
    int i = -1;
    switch (body[0]) {
    case IWN5000_PHY_CALIB_LO: i = 1; break;
    case IWN5000_PHY_CALIB_TX_IQ: i = 2; break;
    case IWN5000_PHY_CALIB_TX_IQ_PERIODIC: i = 3; break;
    case IWN5000_PHY_CALIB_BASE_BAND: i = 4; break;
    }
    if (i < 0) return;
    memcpy(calibration[i], body, (usize)size);
    calibrationSize[i] = size;
}

void schedule(int queue, int index, u16 value) {
    volatile u16* w = reinterpret_cast<volatile u16*>(sched.v) + queue * IWN5000_SCHED_COUNT + index;
    w[0] = value;
    if (index < IWN_SCHED_WINSZ) w[IWN_TX_RING_COUNT] = value;       // начало кольца повторяется за концом
}

void onSent(const iwn_rx_desc& d, const u8* body, int size) {
    iwn5000_tx_stat s;
    if (d.qid != DATA_QUEUE || size < (int)sizeof s) return;
    memcpy(&s, body, sizeof s);
    if (s.nframes != 1) return;
    // Номер из ответа обязан лежать среди отправленных.
    const int waiting = (dataAt - dataTail) & 255, ahead = (d.idx - dataTail) & 255;
    if (ahead >= waiting) return;
    schedule(DATA_QUEUE, d.idx, (u16)((reinterpret_cast<u16*>(sched.v)[DATA_QUEUE * IWN5000_SCHED_COUNT + d.idx] & 0xf000) | 1));
    dataTail = (d.idx + 1) & 255;
    sentAt = nowMs();
    const u32 status = s.stat.status & 0xff;
    const bool lost = status != IWN_TX_STATUS_SUCCESS && status != IWN_TX_STATUS_DIRECT_DONE;
    ++rate.sent; rate.retried += s.ackfailcnt; rate.lost += lost;
    counters.retries += s.ackfailcnt; counters.failed += lost;
}

void onStatistics(const iwn_stats& s, bool beacon);

void notifications() {
    const int until = reinterpret_cast<volatile iwn_rx_status*>(rxStatus.v)->closed_count & 0xfff;
    if (until >= IWN_RX_RING_COUNT || until == rxAt) return;
    asm volatile("" ::: "memory");
    while (rxAt != until) {
        const u8* b = rxBuffers.v + rxAt * IWN_RBUF_SIZE;
        iwn_rx_desc d;
        memcpy(&d, b, sizeof d);
        const u8* body = b + sizeof d;
        // Длина считает и четыре байта самого описания.
        int size = (int)(d.len & IWN_RX_DESC_LEN_MASK) - 4;
        if (size > IWN_RBUF_SIZE - (int)sizeof d) size = 0;
        if (size < 0) size = 0;
        if (d.qid == CMD_QUEUE && d.idx == ((commandAt - 1) & 255)) commandDone = true;
        switch (d.type) {
        case IWN_UC_READY: {
            iwn_ucode_info u;
            constexpr int COMMON = __builtin_offsetof(iwn_ucode_info, volt);     // дальше только у калибровочной
            if (size < COMMON) break;
            memcpy(&u, body, COMMON);
            alive = u.valid == 1;
            break;
        }
        case IWN_RX_PHY: if (size >= (int)sizeof phy) { memcpy(&phy, body, sizeof phy); havePhy = true; } break;
        case IWN_MPDU_RX_DONE: onFrame(body, size); break;
        case IWN_TX_DONE: onSent(d, body, size); break;
        case IWN_RX_STATISTICS: case IWN_BEACON_STATISTICS:
            if (size >= (int)sizeof(iwn_stats)) { static iwn_stats s; memcpy(&s, body, sizeof s); onStatistics(s, d.type == IWN_BEACON_STATISTICS); }
            break;
        case IWN5000_CALIBRATION_RESULT: if (!calibrated) onCalibration(body, size); break;
        case IWN5000_CALIBRATION_DONE: calibrationDone = true; break;
        }
        rxAt = (rxAt + 1) % IWN_RX_RING_COUNT;
    }
    wr(IWN_FH_RX_WPTR, (u32)((until ? until : IWN_RX_RING_COUNT) - 1) & ~7u);
}

void pump() {
    const u32 a = rd(IWN_INT);
    if (a == 0xffffffff || (a & 0xfffffff0) == 0xa5a5a5a0) { crashed = true; return; }
    const u32 b = rd(IWN_FH_INT);
    if (a) wr(IWN_INT, a);
    if (b) wr(IWN_FH_INT, b);
    if ((a & IWN_INT_FH_TX) || (b & IWN_FH_INT_TX)) loaded = true;
    if (a & (IWN_INT_SW_ERR | IWN_INT_HW_ERR)) { klog::f("iwn: прошивка упала, прерывание %x\n", a); crashed = true; }
    if (a & IWN_INT_CT_REACHED) klog::f("iwn: карта перегрелась\n");
    if (rxStatus.v) notifications();
}
bool waitFor(const bool& flag, int ms) {
    const u64 end = nowMs() + (u64)ms;
    for (int i = 0;; ++i) {
        pump();
        if (flag) return true;
        if (crashed || nowMs() > end) return false;
        bus.delay(i < 50 ? 50 : 1000);
    }
}

// ---------------- Команды ----------------
void describe(Dma& ring, int index, int segments, const u64* p, const int* n) {
    iwn_tx_desc& d = reinterpret_cast<iwn_tx_desc*>(ring.v)[index];
    memset(&d, 0, sizeof d);
    for (int i = 0; i < segments; ++i) {
        d.segs[i].addr = IWN_LOADDR(p[i]);
        d.segs[i].len = (u16)(IWN_HIADDR(p[i]) | (u64)n[i] << 4);
    }
    d.nsegs = (u8)segments;
}

bool command(int code, const void* data, int size) {
    if (crashed || size > COMMAND_MAX) return false;
    u8* c = commandBuffer.v;
    c[0] = (u8)code; c[1] = 0; c[2] = (u8)commandAt; c[3] = CMD_QUEUE;
    memcpy(c + 4, data, (usize)size);
    const int total = size + 4;
    describe(commandRing, commandAt, 1, &commandBuffer.p, &total);
    schedule(CMD_QUEUE, commandAt, 8);
    asm volatile("" ::: "memory");
    commandAt = (commandAt + 1) & 255;
    commandDone = false;
    wr(IWN_HBUS_TARG_WRPTR, CMD_QUEUE << 8 | (u32)commandAt);
    if (waitFor(commandDone, COMMAND_MS)) return true;
    klog::f("iwn: команда %d осталась без ответа\n", code);
    crashed = true;
    return false;
}
template <class T> bool command(int code, const T& data) { return command(code, &data, (int)sizeof data); }

// ---------------- Загрузка прошивки ----------------
bool loadPart(u32 to, const u8* from, int size) {
    memcpy(firmwareBuffer.v, from, (usize)size);
    if (!lock()) return false;
    loaded = false;
    wr(IWN_FH_TX_CONFIG(IWN_SRVC_DMACHNL), IWN_FH_TX_CONFIG_DMA_PAUSE);
    wr(IWN_FH_SRAM_ADDR(IWN_SRVC_DMACHNL), to);
    wr(IWN_FH_TFBD_CTRL0(IWN_SRVC_DMACHNL), IWN_LOADDR(firmwareBuffer.p));
    wr(IWN_FH_TFBD_CTRL1(IWN_SRVC_DMACHNL), (u32)IWN_HIADDR(firmwareBuffer.p) << 28 | (u32)size);
    wr(IWN_FH_TXBUF_STATUS(IWN_SRVC_DMACHNL), IWN_FH_TXBUF_STATUS_TBNUM(1) | IWN_FH_TXBUF_STATUS_TBIDX(1) | IWN_FH_TXBUF_STATUS_TFBD_VALID);
    wr(IWN_FH_TX_CONFIG(IWN_SRVC_DMACHNL), IWN_FH_TX_CONFIG_DMA_ENA | IWN_FH_TX_CONFIG_CIRQ_HOST_ENDTFD);
    unlock();
    return waitFor(loaded, LOAD_MS);
}

bool prepareRings() {
    if (!lock()) return false;
    innerWrite(IWN_APMG_PS, innerRead(IWN_APMG_PS) & ~IWN_APMG_PS_PWR_SRC_MASK);
    unlock();
    if (IWN_RFCFG_TYPE(radioConfig) < 3)
        set(IWN_HW_IF_CONFIG, IWN_RFCFG_TYPE(radioConfig) | IWN_RFCFG_STEP(radioConfig) | IWN_RFCFG_DASH(radioConfig));
    set(IWN_HW_IF_CONFIG, IWN_HW_IF_CONFIG_RADIO_SI | IWN_HW_IF_CONFIG_MAC_SI);
    if (!lock()) return false;
    innerWrite(IWN_APMG_PS, innerRead(IWN_APMG_PS) | IWN_APMG_PS_EARLY_PWROFF_DIS);

    u32* ring = reinterpret_cast<u32*>(rxDesc.v);
    for (int i = 0; i < IWN_RX_RING_COUNT; ++i) ring[i] = (u32)((rxBuffers.p + (u64)i * IWN_RBUF_SIZE) >> 8);
    memset(rxStatus.v, 0, sizeof(iwn_rx_status));
    rxAt = 0;
    wr(IWN_FH_RX_CONFIG, 0);
    wr(IWN_FH_RX_WPTR, 0);
    wr(IWN_FH_RX_BASE, (u32)(rxDesc.p >> 8));
    wr(IWN_FH_STATUS_WPTR, (u32)(rxStatus.p >> 4));
    wr(IWN_FH_RX_CONFIG, IWN_FH_RX_CONFIG_ENA | IWN_FH_RX_CONFIG_IGN_RXF_EMPTY | IWN_FH_RX_CONFIG_IRQ_DST_HOST |
                         IWN_FH_RX_CONFIG_SINGLE_FRAME | IWN_FH_RX_CONFIG_RB_TIMEOUT(0x11) | IWN_FH_RX_CONFIG_NRBD(IWN_RX_RING_COUNT_LOG));
    unlock();
    wr(IWN_FH_RX_WPTR, (IWN_RX_RING_COUNT - 1) & ~7);

    if (!lock()) return false;
    innerWrite(IWN5000_SCHED_TXFACT, 0);
    wr(IWN_FH_KW_ADDR, (u32)(warm.p >> 4));
    memset(dataRing.v, 0, IWN_TX_RING_COUNT * sizeof(iwn_tx_desc));
    memset(commandRing.v, 0, IWN_TX_RING_COUNT * sizeof(iwn_tx_desc));
    memset(sched.v, 0, IWN5000_SCHEDSZ);
    dataAt = dataTail = commandAt = 0;
    for (int q = 0; q < IWN5000_NTXQUEUES; ++q)
        wr((u32)IWN_FH_CBBC_QUEUE(q), (u32)((q == DATA_QUEUE ? dataRing : q == CMD_QUEUE ? commandRing : idleRing).p >> 8));
    unlock();
    for (int c = 0; c < IWN5000_NDMACHNLS; ++c) wr(IWN_FH_TX_CONFIG((u32)c), IWN_FH_TX_CONFIG_DMA_ENA | IWN_FH_TX_CONFIG_DMA_CREDIT_ENA);
    return true;
}

bool scheduler() {
    if (!lock()) return false;
    const u32 base = innerRead(IWN_SCHED_SRAM_ADDR);
    for (u32 i = 0; i < IWN5000_SCHED_CTX_LEN; i += 4) memoryWrite(base + IWN5000_SCHED_CTX_OFF + i, 0);
    innerWrite(IWN5000_SCHED_DRAM_ADDR, (u32)(sched.p >> 10));
    innerWrite(IWN5000_SCHED_CHAINEXT_EN, 0);
    set(IWN_FH_TX_CHICKEN, IWN_FH_TX_CHICKEN_SCHED_RETRY);
    innerWrite(IWN5000_SCHED_QCHAIN_SEL, 0xfffef);
    innerWrite(IWN5000_SCHED_AGGR_SEL, 0);
    for (u32 q = 0; q < IWN5000_NTXQUEUES; ++q) {
        innerWrite(IWN5000_SCHED_QUEUE_RDPTR(q), 0);
        wr(IWN_HBUS_TARG_WRPTR, q << 8);
        memoryWrite(base + IWN5000_SCHED_QUEUE_OFFSET(q), 0);
        memoryWrite(base + IWN5000_SCHED_QUEUE_OFFSET(q) + 4, IWN_SCHED_LIMIT << 16 | IWN_SCHED_WINSZ);
    }
    innerWrite(IWN5000_SCHED_INTR_MASK, 0xfffff);
    innerWrite(IWN5000_SCHED_TXFACT, 0xff);
    static constexpr u8 FIFO[] = { 3, 2, 1, 0, 7, 5, 6 };
    for (u32 q = 0; q < 7; ++q) innerWrite(IWN5000_SCHED_QUEUE_STATUS(q), IWN5000_TXQ_STATUS_ACTIVE | FIFO[q]);
    unlock();
    return true;
}

bool boot(const Part& p) {
    crashed = alive = false;
    wr(IWN_INT, PENDING_ALL);
    if (!powerUp()) return fail("карта не включилась");
    if (!prepareRings()) return fail("карта не отдаёт управление");
    wr(IWN_UCODE_GP1_CLR, IWN_UCODE_GP1_RFKILL);
    wr(IWN_UCODE_GP1_CLR, IWN_UCODE_GP1_CMD_BLOCKED);
    wr(IWN_INT, PENDING_ALL);
    wr(IWN_INT_COALESCING, 512 / 8);
    wr(IWN_INT_MASK, IWN_INT_MASK_DEF);                  // линия закрыта в PCI, маска нужна, чтобы события копились
    wr(IWN_UCODE_GP1_CLR, IWN_UCODE_GP1_RFKILL);
    wr(IWN_UCODE_GP1_CLR, IWN_UCODE_GP1_RFKILL);
    if (!loadPart(IWN_FW_TEXT_BASE, p.text, p.textSize) || !loadPart(IWN_FW_DATA_BASE, p.data, p.dataSize)) return fail("прошивка не загрузилась");
    wr(IWN_RESET, 0);
    if (!waitFor(alive, ALIVE_MS)) return fail("прошивка не запустилась");
    if (!scheduler()) return fail("карта не отдаёт управление");

    iwn5000_wimax_coex wimax;
    memset(&wimax, 0, sizeof wimax);
    iwn5000_phy_calib_crystal k;
    memset(&k, 0, sizeof k);
    k.code = IWN5000_PHY_CALIB_CRYSTAL; k.ngroups = 1; k.isvalid = 1;
    k.cap_pin[0] = (u8)crystal; k.cap_pin[1] = (u8)(crystal >> 16);
    return (command(IWN5000_CMD_WIMAX_COEX, wimax) && command(IWN_CMD_PHY_CALIB, k)) || fail("прошивка не отвечает на команды");
}

void halt() {
    wr(IWN_RESET, IWN_RESET_NEVO);
    wr(IWN_INT_MASK, 0);
    wr(IWN_INT, PENDING_ALL);
    wr(IWN_FH_INT, PENDING_ALL);
    unlock();
    innerWrite(IWN5000_SCHED_TXFACT, 0);
    if (lock()) {
        for (int c = 0; c < IWN5000_NDMACHNLS; ++c) {
            wr(IWN_FH_TX_CONFIG((u32)c), 0);
            until([c] { return rd(IWN_FH_TX_STATUS) & (u32)IWN_FH_TX_STATUS_IDLE(c); }, 200);
        }
        wr(IWN_FH_RX_CONFIG, 0);
        until([] { return rd(IWN_FH_RX_STATUS) & IWN_FH_RX_STATUS_IDLE; }, 1000);
        innerWrite(IWN_APMG_CLK_DIS, IWN_APMG_CLK_CTRL_DMA_CLK_RQT);
        unlock();
    }
    bus.delay(5);
    powerDown();
    havePhy = false;
}

bool calibrate() {
    memset(calibrationSize, 0, sizeof calibrationSize);
    calibrationDone = false;
    if (!boot(initPart)) return false;
    iwn5000_calib_config q;
    memset(&q, 0, sizeof q);
    q.ucode.once.enable = q.ucode.once.start = q.ucode.once.send = q.ucode.flags = 0xffffffff;
    if (!command(IWN5000_CMD_CALIB_CONFIG, q) || !waitFor(calibrationDone, CALIBRATE_MS)) return fail("калибровка не закончилась");
    calibrated = true;
    halt();
    return true;
}

// ---------------- Настройка ----------------
u8 antenna() { return (u8)IWN_LSB(txChains); }

bool txPower() {
    iwn5000_cmd_txpower c;
    memset(&c, 0, sizeof c);
    c.global_limit = 2 * IWN5000_TXPOWER_MAX_DBM; c.flags = IWN5000_TXPOWER_NO_CLOSED; c.srv_limit = IWN5000_TXPOWER_AUTO;
    return command(IWN_CMD_TXPOWER_DBM, c);
}

bool node(u8 id, const u8 address[6]) {
    iwn_node_info n;
    memset(&n, 0, sizeof n);
    memcpy(n.macaddr, address, 6); n.id = id;
    return command(IWN_CMD_ADD_NODE, n);
}

int steps() { return rxon.chan > 14 ? (int)sizeof LADDER_5G : (int)sizeof LADDER_2G; }
int ladder(int step) { return rxon.chan > 14 ? LADDER_5G[step] : LADDER_2G[step]; }

// С какой скорости начинать и на какие отступать, если точка не подтверждает.
bool linkQuality(u8 id, int step) {
    iwn_cmd_link_quality q;
    memset(&q, 0, sizeof q);
    q.id = id;
    q.antmsk_1stream = antenna(); q.antmsk_2stream = IWN_ANT_AB;
    q.ampdu_max = IWN_AMPDU_MAX_NO_AGG; q.ampdu_threshold = 3; q.ampdu_limit = 4000;
    for (int i = 0; i < IWN_MAX_TX_RETRIES; ++i) {
        const iwn_rate& r = iwn_rates[ladder(step > i ? step - i : 0)];
        q.retry[i].plcp = r.plcp;
        q.retry[i].rflags = (u8)(r.flags | IWN_RFLAG_ANT(antenna()));
    }
    return command(IWN_CMD_LINK_QUALITY, q);
}

bool broadcastNode() {
    static constexpr u8 ALL[6] = { 255, 255, 255, 255, 255, 255 };
    return node(IWN5000_ID_BROADCAST, ALL) && linkQuality(IWN5000_ID_BROADCAST, 0);
}

int bits(int m) { return (m & 1) + (m >> 1 & 1) + (m >> 2 & 1); }

void fillRxon(int channel, const u8* bssid, int aid) {
    memset(&rxon, 0, sizeof rxon);
    memcpy(rxon.myaddr, mac, 6); memcpy(rxon.wlap, mac, 6);
    if (bssid) memcpy(rxon.bssid, bssid, 6);
    rxon.mode = IWN_MODE_STA;
    rxon.chan = (u8)channel;
    rxon.associd = (u16)aid;
    rxon.flags = (u32)IWN_RXON_TSF | (u32)IWN_RXON_CTS_TO_SELF | (channel <= 14 ? IWN_RXON_AUTO | IWN_RXON_24GHZ : 0);
    rxon.filter = IWN_FILTER_MULTICAST | (aid ? IWN_FILTER_BSS : IWN_FILTER_BEACON);
    rxon.cck_mask = channel <= 14 ? 0x0f : 0;
    rxon.ofdm_mask = 0x15;
    rxon.ht_single_mask = rxon.ht_dual_mask = rxon.ht_triple_mask = 0xff;
    rxon.rxchain = (u16)(IWN_RXCHAIN_VALID(rxChains) | IWN_RXCHAIN_MIMO_COUNT(bits(rxChains)) | IWN_RXCHAIN_IDLE_COUNT(bits(rxChains)));
}

bool configure() {
    const u32 chains = txChains;
    iwn_bluetooth bt;
    memset(&bt, 0, sizeof bt);
    bt.flags = IWN_BT_COEX_CHAN_ANN | IWN_BT_COEX_BT_PRIO; bt.lead_time = IWN_BT_LEAD_TIME_DEF; bt.max_kill = IWN_BT_MAX_KILL_DEF;
    iwn_critical_temp hot;
    memset(&hot, 0, sizeof hot);
    hot.tempR = 110;
    iwn_pmgt_cmd awake;
    memset(&awake, 0, sizeof awake);
    if (!bus.l0s) awake.flags = IWN_PS_PCI_PMGT;
    fillRxon(channels[0], nullptr, 0);
    if (!command(IWN5000_CMD_TX_ANT_CONFIG, chains) || !command(IWN_CMD_BT_COEX, bt) || !command(IWN_CMD_RXON, rxon) ||
        !broadcastNode() || !txPower()) return false;
    wr(IWN_UCODE_GP1_CLR, IWN_UCODE_GP1_CTEMP_STOP_RF);
    return command(IWN_CMD_SET_CRITICAL_TEMP, hot) && command(IWN_CMD_SET_POWER_MODE, awake);
}

// ---------------- Чувствительность приёма ----------------
constexpr const iwn_sensitivity_limits& LIMIT = iwn5000_sensitivity_limits;

bool sendSensitivity() {
    iwn_enhanced_sensitivity_cmd c;
    memset(&c, 0, sizeof c);
    c.which = IWN_SENSITIVITY_WORKTBL;
    c.corr_ofdm_x1 = (u16)sense.ofdmX1; c.corr_ofdm_mrc_x1 = (u16)sense.ofdmMrcX1;
    c.corr_ofdm_x4 = (u16)sense.ofdmX4; c.corr_ofdm_mrc_x4 = (u16)sense.ofdmMrcX4;
    c.energy_ofdm = (u16)LIMIT.energy_ofdm; c.energy_ofdm_th = 62;
    c.corr_cck_x4 = (u16)sense.cckX4; c.corr_cck_mrc_x4 = (u16)sense.cckMrcX4; c.energy_cck = (u16)sense.energyCck;
    c.corr_barker = 190; c.corr_barker_mrc = 390;
    if (enhanced) {
        c.ofdm_det_slope_mrc = 668; c.ofdm_det_icept_mrc = 4; c.ofdm_det_slope = 486; c.ofdm_det_icept = 37;
        c.cck_det_slope_mrc = 853; c.cck_det_icept_mrc = 4; c.cck_det_slope = 476; c.cck_det_icept = 99;
    }
    return command(IWN_CMD_SET_SENSITIVITY, &c, enhanced ? (int)sizeof c : (int)sizeof(iwn_sensitivity_cmd));
}

bool askStatistics() { const u32 flags = 0; statisticsAt = nowMs(); return command(IWN_CMD_GET_STATISTICS, flags); }

bool startSense() {
    memset(&sense, 0, sizeof sense);
    sense.wasNoisy = true;
    sense.ofdmX1 = LIMIT.min_ofdm_x1; sense.ofdmMrcX1 = LIMIT.min_ofdm_mrc_x1;
    sense.ofdmX4 = LIMIT.min_ofdm_x4; sense.ofdmMrcX4 = LIMIT.min_ofdm_mrc_x4;
    sense.cckX4 = 125; sense.cckMrcX4 = LIMIT.min_cck_mrc_x4; sense.energyCck = LIMIT.energy_cck;
    iwn_phy_calib gains;
    memset(&gains, 0, sizeof gains);
    gains.code = resetGain; gains.ngroups = 1; gains.isvalid = 1;
    if (!sendSensitivity() || !command(IWN_CMD_PHY_CALIB, gains) || !askStatistics()) return false;
    sense.state = Sense::COLLECT;
    return true;
}

u32 most(u32 a, u32 b) { return a > b ? a : b; }
u32 least(u32 a, u32 b) { return a < b ? a : b; }

// Команды нельзя слать из разбора уведомлений, поэтому здесь только решаем, а шлёт service().
bool gainsDue = false, sensitivityDue = false;

void collectNoise(const iwn_rx_general_stats& g) {
    for (int i = 0; i < 3; ++i) { sense.rssi[i] += g.rssi[i] & 0xff; sense.noise[i] += g.noise[i] & 0xff; }
    if (++sense.beacons < SETTLE_BEACONS) return;
    gainsDue = true;
    sense.state = Sense::TUNE;
}

// Усиление антенн выравнивается по первой: шум у них разный.
bool sendGains() {
    const u32 top = most(most(sense.rssi[0], sense.rssi[1]), sense.rssi[2]);
    iwn_phy_calib_gain c;
    memset(&c, 0, sizeof c);
    c.code = noiseGain; c.ngroups = 1; c.isvalid = 1;
    int first = 0;
    while (first < 2 && !(rxChains >> first & 1)) ++first;
    for (int i = first + 1; i < 3; ++i) {
        if (!(rxChains >> i & 1) || top - sense.rssi[i] > 15 * SETTLE_BEACONS) continue;   // антенны нет
        const int delta = ((int)sense.noise[first] - (int)sense.noise[i]) / 30;
        const int size = delta < 0 ? -delta : delta;
        c.gain[i] = (i8)((size > 3 ? 3 : size) | (delta < 0 ? 4 : 0));
    }
    return command(IWN_CMD_PHY_CALIB, c);
}

void raise(u32& v, u32 by, u32 top) { if (v < top) { v = v + by < top ? v + by : top; sensitivityDue = true; } }
void lower(u32& v, u32 by, u32 floor) { if (v > floor) { v = v > floor + by ? v - by : floor; sensitivityDue = true; } }

void tuneSense(const iwn_rx_stats& s) {
    const u32 on = s.general.load;
    if (!on) return;
    u32 wrong = (s.ofdm.bad_plcp - sense.badOfdm + s.ofdm.fa - sense.falseOfdm) * 200 * 1024;
    sense.badOfdm = s.ofdm.bad_plcp; sense.falseOfdm = s.ofdm.fa;
    if (wrong > 50 * on) {
        raise(sense.ofdmX1, 1, LIMIT.max_ofdm_x1); raise(sense.ofdmMrcX1, 1, LIMIT.max_ofdm_mrc_x1);
        raise(sense.ofdmX4, 1, LIMIT.max_ofdm_x4); raise(sense.ofdmMrcX4, 1, LIMIT.max_ofdm_mrc_x4);
    } else if (wrong < 5 * on) {
        lower(sense.ofdmX1, 1, LIMIT.min_ofdm_x1); lower(sense.ofdmMrcX1, 1, LIMIT.min_ofdm_mrc_x1);
        lower(sense.ofdmX4, 1, LIMIT.min_ofdm_x4); lower(sense.ofdmMrcX4, 1, LIMIT.min_ofdm_mrc_x4);
    }
    u32 loud = 0, noise = 0, floor = 0;
    for (int i = 0; i < 3; ++i) loud = most(loud, s.general.noise[i] >> 8 & 0xff);
    sense.noises[sense.noiseAt] = (u8)loud; sense.noiseAt = (sense.noiseAt + 1) % 20;
    for (u8 n : sense.noises) noise = most(noise, n);
    sense.energies[sense.energyAt] = least(least(s.general.energy[0], s.general.energy[1]), s.general.energy[2]);
    sense.energyAt = (sense.energyAt + 1) % 10;
    for (u32 e : sense.energies) floor = most(floor, e);
    floor += 6;

    wrong = (s.cck.bad_plcp - sense.badCck + s.cck.fa - sense.falseCck) * 200 * 1024;
    sense.badCck = s.cck.bad_plcp; sense.falseCck = s.cck.fa;
    if (wrong > 50 * on) {
        sense.wasNoisy = true; sense.quiet = 0;
        if (sense.cckX4 > 160) { sense.noiseRef = (u8)noise; if (sense.energyCck > 2) lower(sense.energyCck, 2, floor); }
        if (sense.cckX4 < 160) { sense.cckX4 = 161; sensitivityDue = true; } else raise(sense.cckX4, 3, LIMIT.max_cck_x4);
        raise(sense.cckMrcX4, 3, LIMIT.max_cck_mrc_x4);
    } else if (wrong < 5 * on) {
        sense.wasNoisy = false;
        if (++sense.quiet > 100 || (int)sense.noiseRef - (int)noise > 2) {
            raise(sense.energyCck, 2, LIMIT.min_energy_cck);
            lower(sense.cckX4, 3, LIMIT.min_cck_x4); lower(sense.cckMrcX4, 3, LIMIT.min_cck_mrc_x4);
        }
    } else {
        sense.quiet = 0; sense.noiseRef = (u8)noise;
        if (sense.wasNoisy) lower(sense.energyCck, 8, floor);
        sense.wasNoisy = false;
    }
}

void onStatistics(const iwn_stats& s, bool beacon) {
    if (!associated) return;
    counters.celsius = (int)s.general.temp;
    int total = 0, heard = 0;
    for (int i = 0; i < 3; ++i) if (int n = (int)(s.rx.general.noise[i] & 0xff)) { total += n; ++heard; }
    if (!heard) return;
    counters.noise = total / heard - 107;
    if (!beacon || s.rx.general.flags != 1) return;
    if (sense.state == Sense::COLLECT) collectNoise(s.rx.general);
    else if (sense.state == Sense::TUNE) tuneSense(s.rx);
}

// ---------------- Радио для Station ----------------
bool apply() { return command(IWN_CMD_RXON, rxon) && txPower(); }

bool tune(int channel, bool scanning) {
    if (!up || crashed) return false;
    associated = false; sense.state = Sense::OFF;
    fillRxon(channel, nullptr, 0);
    if (!scanning) return true;                          // включит associate(), она зовётся следом
    return command(IWN_CMD_RXON, rxon);
}

bool joinChannel(const u8 bssid[6]) {
    memcpy(target, bssid, 6);
    fillRxon(rxon.chan, bssid, 0);
    if (!apply() || !broadcastNode()) return false;
    // На части каналов прошивка молчит, пока сама не услышит точку.
    wantBeacon = true;
    const u64 end = nowMs() + HEAR_MS;
    while (wantBeacon && !crashed && nowMs() < end) { bus.delay(1000); pump(); }
    return !crashed;
}

bool joinNetwork(const u8 bssid[6], int aid) {
    iwn_cmd_timing t;
    memset(&t, 0, sizeof t);
    const u64 every = (u64)beaconInterval * 1024;
    t.tstamp = beaconTime; t.bintval = beaconInterval; t.lintval = 10;
    t.binitval = (u32)(every - beaconTime % every);
    if (!command(IWN_CMD_TIMING, t)) return false;
    fillRxon(rxon.chan, bssid, aid);
    rate = Rate{};
    rate.at = nowMs();
    if (!apply() || !node(IWN_ID_BSS, bssid) || !linkQuality(IWN_ID_BSS, rate.step)) return false;
    associated = true;
    gainsDue = sensitivityDue = false;
    if (!startSense()) return false;
    clear(IWN_LED, IWN_LED_BSM_CTRL);
    iwn_cmd_led led;
    memset(&led, 0, sizeof led);
    led.which = IWN_LED_LINK; led.unit = 10000; led.on = 1;
    return command(IWN_CMD_SET_LED, led);
}

void associate(const u8 bssid[6], int aid) {
    if (!up || crashed) return;
    if (!(aid ? joinNetwork(bssid, aid) : joinChannel(bssid))) klog::f("iwn: точка %s не настроилась\n", aid ? "после входа" : "перед входом");
}

Sent transmit(u8* f, int n, bool data) {
    if (!up || crashed || n < HEADER || n > SLOT - PAYLOAD_AT) return Sent::FAILED;
    if (((dataAt - dataTail) & 255) >= SLOTS - 1) return Sent::BUSY;
    const bool group = f[4] & 1, toStation = data && associated && !group;
    const int header = (f[0] & 0x8c) == 0x88 ? HEADER + 2 : HEADER, pad = header & 2, body = n - header;
    u8* slot = slots.v + (dataAt % SLOTS) * SLOT;
    const u64 at = slots.p + (u64)(dataAt % SLOTS) * SLOT;
    slot[0] = IWN_CMD_TX_DATA; slot[1] = 0; slot[2] = (u8)dataAt; slot[3] = DATA_QUEUE;
    iwn_cmd_data t;
    memset(&t, 0, sizeof t);
    t.len = (u16)n;
    t.flags = (group ? 0u : (u32)IWN_TX_NEED_ACK) | (pad ? (u32)IWN_TX_NEED_PADDING : 0u) | (toStation ? (u32)IWN_TX_LINKQ : 0u);
    const iwn_rate& r = iwn_rates[ladder(toStation ? rate.step : 0)];
    t.plcp = r.plcp;
    t.rflags = (u8)(r.flags | (toStation ? 0 : IWN_RFLAG_ANT(antenna())));
    t.id = toStation ? IWN_ID_BSS : IWN5000_ID_BROADCAST;
    t.lifetime = IWN_LIFETIME_INFINITE;
    t.loaddr = IWN_LOADDR(at + 12); t.hiaddr = (u8)IWN_HIADDR(at + 12);   // сюда чип пишет ход отправки
    t.rts_ntries = 60; t.data_ntries = 15;
    if (!(f[0] & 0x0c)) t.timeout = (f[0] & 0xf0) == 0 ? 3 : 2;
    memcpy(slot + 4, &t, sizeof t);
    memcpy(slot + 4 + sizeof t, f, (usize)header);
    memset(slot + 4 + sizeof t + header, 0, (usize)pad);
    memcpy(slot + PAYLOAD_AT, f + header, (usize)body);
    const u64 p[2] = { at, at + PAYLOAD_AT };
    const int size[2] = { 4 + (int)sizeof t + header + pad, body };
    static_assert(4 + sizeof t + HEADER + 4 <= PAYLOAD_AT);
    describe(dataRing, dataAt, body ? 2 : 1, p, size);
    schedule(DATA_QUEUE, dataAt, (u16)(t.id << 12 | (n + 8)));
    asm volatile("" ::: "memory");
    if (dataAt == dataTail) sentAt = nowMs();
    dataAt = (dataAt + 1) & 255;
    wr(IWN_HBUS_TARG_WRPTR, DATA_QUEUE << 8 | (u32)dataAt);
    ++counters.sent;
    return Sent::OK;
}

void power(bool on) { if (on && (!up || crashed)) { stopChip(); startChip(); } else if (!on && up) stopChip(); }

// Вверх после двух спокойных отрезков, вниз сразу. Неудачная проба удлиняет ожидание следующей.
void adapt() {
    if (rate.sent < 5) { rate.sent = rate.retried = rate.lost = 0; return; }
    const int was = rate.step;
    if (rate.lost * 4 > rate.sent || rate.retried > rate.sent) {
        if (rate.step) --rate.step;
        rate.need = rate.need < 16 ? rate.need * 2 : 16; rate.good = 0;
    } else if (rate.retried * 3 < rate.sent && ++rate.good >= rate.need) {
        rate.good = 0;
        if (rate.step + 1 < steps()) ++rate.step;
        else rate.need = 2;
    }
    rate.sent = rate.retried = rate.lost = 0;
    if (rate.step != was) linkQuality(IWN_ID_BSS, rate.step);
}
}

// ---------------- Наружу ----------------
bool attach(const Bus& b, const u8* firmware, int size, u8 out[6]) {
    bus = b;
    up = calibrated = crashed = associated = enhanced = false;
    mainPart = initPart = Part{};
    counters = Stats{};
    const u32 id = rd(IWN_HW_REV);
    if (id == 0xffffffff) return fail("карта не отвечает");
    const u32 type = (id & IWN_HW_REV_TYPE_MASK) >> IWN_HW_REV_TYPE_SHIFT;
    if (type == IWN_HW_REV_TYPE_5100) name = "Intel WiFi Link 5100";
    else if (type == IWN_HW_REV_TYPE_5300) name = "Intel WiFi Link 5300";
    else if (type == IWN_HW_REV_TYPE_5350) name = "Intel WiMAX/WiFi Link 5350";
    else { klog::f("iwn: чип %x\n", id); return fail("этот чип драйвер не знает"); }
    if (!parseFirmware(firmware, size)) return fail("файл прошивки испорчен");
    if (!takeOver()) return fail("карту держит процессор управления");
    if (!powerUp()) return fail("карта не включилась");
    const bool read = romLoad();
    powerDown();
    if (!read) return fail("память карты не читается");
    // У 5100 в памяти записаны неверные антенны.
    txChains = type == IWN_HW_REV_TYPE_5100 ? IWN_ANT_B : (u8)(IWN_RFCFG_TXANTMSK(radioConfig) & IWN_ANT_ABC);
    rxChains = type == IWN_HW_REV_TYPE_5100 ? IWN_ANT_AB : (u8)(IWN_RFCFG_RXANTMSK(radioConfig) & IWN_ANT_ABC);
    if (!txChains || !rxChains) return fail("память карты не читается");

    const struct { Dma* to; int bytes; } need[] = {
        { &rxDesc, 4096 }, { &rxStatus, 4096 }, { &rxBuffers, IWN_RX_RING_COUNT * IWN_RBUF_SIZE }, { &sched, IWN5000_SCHEDSZ }, { &warm, 4096 },
        { &idleRing, IWN_TX_RING_COUNT * (int)sizeof(iwn_tx_desc) }, { &dataRing, IWN_TX_RING_COUNT * (int)sizeof(iwn_tx_desc) },
        { &commandRing, IWN_TX_RING_COUNT * (int)sizeof(iwn_tx_desc) }, { &slots, SLOTS * SLOT }, { &commandBuffer, 4096 }, { &firmwareBuffer, IWN5000_FWSZ },
    };
    for (const auto& n : need) if (!n.to->v && !(n.to->v = static_cast<u8*>(bus.dma(n.bytes, n.to->p)))) return fail("не хватило памяти");
    memcpy(out, mac, 6);
    fault = nullptr;
    return true;
}

bool startChip() {
    if (up) return true;
    if (!mainPart.text || !txChains) return false;
    if (!radioAllowed()) return fail("радио выключено переключателем на корпусе");
    deferHead = deferCount = 0;
    associated = false; sense.state = Sense::OFF;
    if (!takeOver()) return fail("карту держит процессор управления");
    if (!calibrated && !calibrate()) { halt(); return false; }
    if (!boot(mainPart)) { halt(); return false; }
    bool ok = true;
    for (int i = 0; i < CALIBRATIONS && ok; ++i) if (calibrationSize[i]) ok = command(IWN_CMD_PHY_CALIB, calibration[i], calibrationSize[i]);
    if (!ok || !configure()) { calibrated = false; halt(); return fail("карта не приняла настройки"); }
    fault = nullptr;
    up = true;
    return true;
}

void stopChip() {
    if (!up) return;
    up = associated = false;
    if (crashed) { calibrated = false; ++counters.restarts; }
    halt();
    crashed = false;
}

bool running() { return up; }
bool radioAllowed() { return rd(IWN_GP_CNTRL) & IWN_GP_CNTRL_RFKILL; }
Radio radio() {
    Radio r;
    r.transmit = transmit; r.tune = tune; r.associate = associate; r.power = power;
    r.channels = channels; r.channelCount = channelCount; r.dwellMs = 130;
    return r;
}

int receive(void (*heard)(u8*, int, int), int limit) {
    if (up && !crashed) pump();
    int n = 0;
    for (; n < limit && deferCount; ++n) {
        static Deferred d;
        const Deferred& from = deferred[deferHead];
        d.length = from.length; d.dbm = from.dbm;
        memcpy(d.data, from.data, (usize)from.length);
        deferHead = (deferHead + 1) % DEFER; --deferCount;
        heard(d.data, d.length, d.dbm);
    }
    return n;
}

bool service() {
    if (!up) return true;
    const u64 now = nowMs();
    if (dataAt != dataTail && now - sentAt > STUCK_MS) { klog::f("iwn: передача стоит %u мс\n", (unsigned)(now - sentAt)); crashed = true; }
    if (crashed) return false;
    if (!associated) return true;
    if (gainsDue) { gainsDue = false; sendGains(); }
    if (sensitivityDue) { sensitivityDue = false; sendSensitivity(); }
    if (now - statisticsAt > STATISTICS_MS) askStatistics();
    if (now - rate.at >= RATE_MS) { rate.at = now; adapt(); }
    return !crashed;
}

const char* error() { return fault; }
const char* model() { return name; }
bool has5GHz() { return fiveGHz; }
int channel() { return rxon.chan; }
Stats stats() { Stats s = counters; s.mbps10 = iwn_rates[ladder(associated ? rate.step : 0)].rate * 5; return s; }
}
