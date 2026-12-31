// ЫвакОС - обвязка вокруг ath9k_hw: память, кольца приёма и передачи, выбор скорости.
// Порядок действий повторяет init.c, main.c, recv.c и xmit.c из ath9k (лицензия ISC).
#include "../ath9k/ath9k/hw.h"
#include "../ath9k/ath9k/hw-ops.h"
#include "../ath9k/ath9k/ar9003_mac.h"
#include "yvak_ath.h"

enum { FCS = 4, QUEUE = 1, LONG_CAL_MS = 30000, MAX_FRAME = 2300 };

static struct {
    volatile u8 *mmio;
    u32 mmio_size;
    struct yvak_ath_memory mem;
    struct ath_hw *ah;
    struct ath9k_hw_cal_data *caldata;
    struct ieee80211_channel chan;
    struct ath9k_channel hwchan;
    const char *error;
    bool ready, scanning, cal_done;
    unsigned lp, hp;                    // следующий буфер каждой очереди приёма
    unsigned tx_head, tx_count;
    unsigned long last_long_cal;
    struct yvak_ath_stats stats;
} g;

static struct ath9k_platform_data *const NO_PLATFORM = 0;
static struct device g_dev;
static struct ieee80211_hw g_hw;

// ---------------- Регистры ----------------
// За границей окна страничная ошибка, поэтому чужой адрес просто не трогаем.
#ifdef YVAK_ATH_SIM
unsigned yvak_ath_sim_read(u32 reg);
void yvak_ath_sim_write(u32 reg, u32 val);
static unsigned io_read(void *hw, u32 reg) { (void)hw; return yvak_ath_sim_read(reg); }
static void io_write(void *hw, u32 val, u32 reg) { (void)hw; yvak_ath_sim_write(reg, val); }
#else
static unsigned io_read(void *hw, u32 reg) {
    (void)hw;
    return reg <= g.mmio_size - 4 ? *(volatile u32 *)(g.mmio + reg) : 0xffffffffu;
}
static void io_write(void *hw, u32 val, u32 reg) {
    (void)hw;
    if (reg <= g.mmio_size - 4) *(volatile u32 *)(g.mmio + reg) = val;
}
#endif
static void io_multi_read(void *hw, u32 *addr, u32 *val, u16 count) { for (int i = 0; i < count; ++i) val[i] = io_read(hw, addr[i]); }
static u32 io_rmw(void *hw, u32 reg, u32 set, u32 clr) {
    u32 v = (io_read(hw, reg) & ~clr) | set;
    io_write(hw, v, reg);
    return v;
}
static void read_cachesize(struct ath_common *common, int *csz) { (void)common; *csz = 16; }
static bool eeprom_read(struct ath_common *common, u32 off, u16 *data) {
    struct ath_hw *ah = common->ah;
    io_read(ah, AR5416_EEPROM_OFFSET + (off << AR5416_EEPROM_S));
    if (!ath9k_hw_wait(ah, AR_EEPROM_STATUS_DATA(ah), AR_EEPROM_STATUS_DATA_BUSY | AR_EEPROM_STATUS_DATA_PROT_ACCESS, 0, AH_WAIT_TIMEOUT)) return false;
    *data = MS(io_read(ah, AR_EEPROM_STATUS_DATA(ah)), AR_EEPROM_STATUS_DATA_VAL);
    return true;
}
static const struct ath_bus_ops BUS = { .ath_bus_type = ATH_PCI, .read_cachesize = read_cachesize, .eeprom_read = eeprom_read };
static void ps_none(struct ath_common *common) { (void)common; }
static const struct ath_ps_ops PS = { .wakeup = ps_none, .restore = ps_none };

// ---------------- То, что ath9k ждёт от соседних файлов ----------------
const char *ath_bus_type_strings[] = { "pci", "ahb", "usb" };
// Страна неизвестна: берём самый строгий из пределов мощности, записанных в карте.
u32 ath_regd_get_band_ctl(struct ath_regulatory *reg, enum nl80211_band band) { (void)reg; (void)band; return SD_NO_CTL; }
// Чипы до AR9300 устроены иначе, их не поддерживаем: до этих заглушек дело не доходит.
int ar9002_hw_rf_claim(struct ath_hw *ah) { (void)ah; return -EOPNOTSUPP; }
int ar9002_hw_attach_ops(struct ath_hw *ah) { (void)ah; return -EOPNOTSUPP; }
void ar9002_hw_load_ani_reg(struct ath_hw *ah, struct ath9k_channel *chan) { (void)ah; (void)chan; }
void ar9002_hw_enable_async_fifo(struct ath_hw *ah) { (void)ah; }
const struct eeprom_ops eep_def_ops, eep_4k_ops, eep_ar9287_ops;

// ---------------- Скорости ----------------
struct rate { u8 code; u16 kbps100; };
static const struct rate OFDM[] = { { 0x0b, 60 }, { 0x0a, 120 }, { 0x09, 240 }, { 0x0d, 360 }, { 0x08, 480 }, { 0x0c, 540 } };
enum { RATES = ARRAY_SIZE(OFDM), CCK_1M = 0x1b, WINDOW = 24 };
static struct { int now, good, bad; } g_rate;

static void rate_reset(void) { g_rate.now = 2; g_rate.good = g_rate.bad = 0; }
// Раз в WINDOW кадров: мало повторов - скорость выше, много - ниже.
static void rate_note(bool first_try) {
    if (first_try) ++g_rate.good; else ++g_rate.bad;
    if (g_rate.bad >= WINDOW / 3) { if (g_rate.now) --g_rate.now; g_rate.good = g_rate.bad = 0; }
    else if (g_rate.good + g_rate.bad >= WINDOW) {
        if (g_rate.bad <= WINDOW / 12 && g_rate.now < RATES - 1) ++g_rate.now;
        g_rate.good = g_rate.bad = 0;
    }
}

// ---------------- Кольца ----------------
static u8 *rx_at(unsigned i) { return (u8 *)g.mem.rx + i * YVAK_ATH_BUF; }
static void rx_give(enum ath9k_rx_qtype q, unsigned slot) {
    unsigned i = q == ATH9K_RX_QUEUE_HP ? YVAK_ATH_RX_LP + slot : slot;
    memset(rx_at(i), 0, g.ah->caps.rx_status_len);
    __asm__ volatile("sfence" ::: "memory");
    ath9k_hw_addrxbuf_edma(g.ah, g.mem.rx_phys + i * YVAK_ATH_BUF, q);
}

static void radio_filter(void) {
    struct ath_hw *ah = g.ah;
    u32 f = ATH9K_RX_FILTER_UCAST | ATH9K_RX_FILTER_BCAST | ATH9K_RX_FILTER_MCAST | (g.scanning ? ATH9K_RX_FILTER_BEACON : ATH9K_RX_FILTER_MYBEACON);
    if (AR_SREV_9462(ah) || AR_SREV_9565(ah)) f |= ATH9K_RX_FILTER_CONTROL_WRAPPER;
    ath9k_hw_setrxfilter(ah, f);
}

static void receive_start(void) {
    struct ath_hw *ah = g.ah;
    g.lp = g.hp = 0;
    ath9k_hw_set_rx_bufsize(ah, YVAK_ATH_BUF - ah->caps.rx_status_len);
    ath9k_hw_rxena(ah);
    for (unsigned i = 0; i < YVAK_ATH_RX_HP; ++i) rx_give(ATH9K_RX_QUEUE_HP, i);
    for (unsigned i = 0; i < YVAK_ATH_RX_LP; ++i) rx_give(ATH9K_RX_QUEUE_LP, i);
    radio_filter();
    ath_hw_setbssidmask(ath9k_hw_common(ah));
    ath9k_hw_setopmode(ah);
    ath9k_hw_setmcastfilter(ah, ~0u, ~0u);
    ath9k_hw_startpcureceive(ah, g.scanning);
}

static void traffic_stop(void) {
    struct ath_hw *ah = g.ah;
    bool reset = false;
    if (!ah->curchan) return;
    ath9k_hw_kill_interrupts(ah);
    ath9k_hw_abortpcurecv(ah);
    ath9k_hw_setrxfilter(ah, 0);
    ath9k_hw_stopdmarecv(ah, &reset);
    ath9k_hw_abort_tx_dma(ah);
}

// ---------------- Включение ----------------
const char *yvak_ath_error(void) { return g.error ? g.error : ""; }
static int fail(const char *why) { g.error = why; return 0; }

int yvak_ath_open(volatile void *mmio, unsigned mmio_size, unsigned short device, const struct yvak_ath_memory *mem) {
    memset(&g, 0, sizeof g);
    g.mmio = mmio; g.mmio_size = mmio_size; g.mem = *mem;
    if (io_read(0, 0x4020) == 0xffffffffu) return fail("карта не отвечает");
    struct ath_hw *ah = g.ah = kzalloc(sizeof *ah, GFP_KERNEL);
    g.caldata = kzalloc(sizeof *g.caldata, GFP_KERNEL);
    if (!ah || !g.caldata) { yvak_ath_close(); return fail("не хватило памяти"); }
    g_dev.platform_data = NO_PLATFORM;
    ah->dev = &g_dev;
    ah->hw = &g_hw;
    ah->hw_version.devid = device;
    ah->ah_flags |= AH_USE_EEPROM;
    ah->led_pin = -1;
    ah->is_pciexpress = true;
    ah->reg_ops.read = io_read; ah->reg_ops.multi_read = io_multi_read;
    ah->reg_ops.write = io_write; ah->reg_ops.rmw = io_rmw;
    struct ath_common *common = ath9k_hw_common(ah);
    common->ops = &ah->reg_ops; common->bus_ops = &BUS; common->ps_ops = &PS;
    common->ah = ah; common->hw = ah->hw; common->cachelsz = 64;
    common->debug_mask = ATH_DBG_FATAL;
    int r = ath9k_hw_init(ah);
    if (r) { yvak_ath_log("ath9k: чип не поднялся, ошибка %d\n", r); yvak_ath_close(); return fail("чип не поднялся"); }
    if (!(ah->caps.hw_caps & ATH9K_HW_CAP_EDMA)) { yvak_ath_close(); return fail("чип старее AR9300"); }

    struct ath9k_tx_queue_info qi;
    memset(&qi, 0, sizeof qi);
    qi.tqi_subtype = QUEUE;
    qi.tqi_aifs = qi.tqi_cwmin = qi.tqi_cwmax = ATH9K_TXQ_USEDEFAULT;
    qi.tqi_qflags = TXQ_FLAG_TXINT_ENABLE;
    if (ath9k_hw_setuptxqueue(ah, ATH9K_TX_QUEUE_DATA, &qi) != QUEUE) { yvak_ath_close(); return fail("нет очереди передачи"); }
    ath9k_hw_setup_statusring(ah, g.mem.status, g.mem.status_phys, YVAK_ATH_TXS);

    common->keymax = AR_KEYTABLE_SIZE;
    if (ah->misc_mode & AR_PCU_MIC_NEW_LOC_ENA) common->crypt_caps |= ATH_CRYPT_CAP_MIC_COMBINED;
    memset(common->bssidmask, 0xff, ETH_ALEN);
    ah->opmode = NL80211_IFTYPE_STATION;
    atomic_set(&ah->intr_ref_cnt, -1);
    ath9k_hw_configpcipowersave(ah, false);
    rate_reset();
    g.ready = true;
    return 1;
}

void yvak_ath_close(void) {
    struct ath_hw *ah = g.ah;
    if (ah && g.ready) { ath9k_hw_setpower(ah, ATH9K_PM_AWAKE); traffic_stop(); ath9k_hw_phy_disable(ah); ath9k_hw_deinit(ah); }
    if (ah) kfree(ah);
    if (g.caldata) kfree(g.caldata);
    g.ah = 0; g.caldata = 0; g.ready = false;
}

void yvak_ath_mac(unsigned char mac[6]) { memcpy(mac, ath9k_hw_common(g.ah)->macaddr, 6); }
unsigned yvak_ath_version(void) { return g.ah ? g.ah->hw_version.macVersion << 8 | g.ah->hw_version.macRev : 0; }
int yvak_ath_has_5ghz(void) { return g.ready && (g.ah->caps.hw_caps & ATH9K_HW_CAP_5GHZ) != 0; }
int yvak_ath_rf_blocked(void) {
    struct ath_hw *ah = g.ah;
    if (!g.ready || !(ah->caps.hw_caps & ATH9K_HW_CAP_RFSILENT)) return 0;
    // У спящего чипа ножки не читаются.
    const bool asleep = ah->power_mode == ATH9K_PM_FULL_SLEEP;
    if (asleep) ath9k_hw_setpower(ah, ATH9K_PM_AWAKE);
    const int blocked = ath9k_hw_gpio_get(ah, ah->rfkill_gpio) == ah->rfkill_polarity;
    if (asleep) ath9k_hw_setpower(ah, ATH9K_PM_FULL_SLEEP);
    return blocked;
}

int yvak_ath_channel(int mhz, int scanning) {
    struct ath_hw *ah = g.ah;
    if (!g.ready) return 0;
    ath9k_hw_setpower(ah, ATH9K_PM_AWAKE);
    traffic_stop();
    const bool five = mhz > 4000;
    if (g.hwchan.channel != mhz) { memset(g.caldata, 0, sizeof *g.caldata); if (!scanning) rate_reset(); }
    g.chan = (struct ieee80211_channel){ .band = five ? NL80211_BAND_5GHZ : NL80211_BAND_2GHZ, .center_freq = mhz, .max_power = 20, .max_reg_power = 20 };
    g.hwchan.chan = &g.chan; g.hwchan.channel = mhz; g.hwchan.channelFlags = five ? CHANNEL_5GHZ : 0;
    g_hw.conf.chandef.chan = &g.chan; g_hw.conf.power_level = 20;
    g.scanning = scanning;
    g.tx_count = g.tx_head = 0;
    g.cal_done = false; g.last_long_cal = yvak_ath_ms();
    ++g.stats.resets;
    int r = ath9k_hw_reset(ah, &g.hwchan, scanning ? 0 : g.caldata, false);
    if (r) { ++g.stats.reset_failed; ah->reset_power_on = false; return 0; }
    ath9k_hw_reset_txstatus_ring(ah);
    if (g.stats.resets == 1) for (u32 i = 0; i < ath9k_hw_common(ah)->keymax; ++i) ath_hw_keyreset(ath9k_hw_common(ah), (u16)i);
    ath9k_hw_set_txpowerlimit(ah, MAX_RATE_POWER, false);
    receive_start();
    return 1;
}

void yvak_ath_associate(const unsigned char bssid[6], unsigned aid) {
    struct ath_common *common = ath9k_hw_common(g.ah);
    memcpy(common->curbssid, bssid, 6);
    common->curaid = aid;
    ath9k_hw_write_associd(g.ah);
}

void yvak_ath_sleep(void) {
    if (!g.ready || g.ah->power_mode == ATH9K_PM_FULL_SLEEP) return;
    traffic_stop();
    ath9k_hw_phy_disable(g.ah);
    ath9k_hw_setpower(g.ah, ATH9K_PM_FULL_SLEEP);
}

// ---------------- Приём ----------------
static int header_length(const u8 *f) {
    int type = f[0] >> 2 & 3;
    if (type != 2) return 24;
    return 24 + ((f[1] & 3) == 3 ? 6 : 0) + (f[0] & 0x80 ? 2 : 0);
}

static void rx_frame(const struct ath_rx_status *rs, u8 *data, yvak_ath_frame handler) {
    // Ключей в чипе нет, расшифровываем сами: ошибки расшифровки здесь не ошибки.
    const u8 bad = rs->rs_status & ~(ATH9K_RXERR_DECRYPT | ATH9K_RXERR_MIC | ATH9K_RXERR_KEYMISS);
    int len = (int)rs->rs_datalen - FCS;
    if (bad || rs->rs_more || len < 24 || len > MAX_FRAME) { ++g.stats.rx_bad; return; }
    int head = header_length(data), pad = head & 3;
    if (pad) {
        if (len < head + pad) return;
        for (int i = head - 1; i >= 0; --i) data[i + pad] = data[i];
        data += pad; len -= pad;
    }
    ++g.stats.rx;
    int noise = g.ah->noise < -60 && g.ah->noise > -125 ? g.ah->noise : ATH_DEFAULT_NOISE_FLOOR;
    handler(data, len, rs->rs_rssi == ATH9K_RSSI_BAD ? noise : noise + rs->rs_rssi);
}

static int rx_queue(enum ath9k_rx_qtype q, unsigned *next, unsigned depth, yvak_ath_frame handler, int limit) {
    int done = 0;
    while (done < limit) {
        u8 *buf = rx_at((q == ATH9K_RX_QUEUE_HP ? YVAK_ATH_RX_LP : 0) + *next);
        struct ath_rx_status rs;
        memset(&rs, 0, sizeof rs);
        int r = ath9k_hw_process_rxdesc_edma(g.ah, &rs, buf);
        if (r == -EINPROGRESS) break;
        __asm__ volatile("lfence" ::: "memory");
        if (!r) rx_frame(&rs, buf + g.ah->caps.rx_status_len, handler); else ++g.stats.rx_bad;
        rx_give(q, *next);
        *next = (*next + 1) % depth;
        ++done;
    }
    return done;
}

int yvak_ath_receive(yvak_ath_frame handler, int limit) {
    if (!g.ready || !g.ah->curchan) return 0;
    int n = rx_queue(ATH9K_RX_QUEUE_HP, &g.hp, YVAK_ATH_RX_HP, handler, limit);
    return n + rx_queue(ATH9K_RX_QUEUE_LP, &g.lp, YVAK_ATH_RX_LP, handler, limit);
}

// ---------------- Передача ----------------
static void set_rate(struct ath_tx_info *info, int slot, u8 code, u16 kbps100, u8 tries) {
    struct ath9k_11n_rate_series *r = &info->rates[slot];
    bool cck = code == CCK_1M;
    r->Rate = code; r->Tries = tries; r->ChSel = g.ah->txchainmask;
    r->PktDuration = ath9k_hw_computetxtime(g.ah, cck ? WLAN_RC_PHY_CCK : WLAN_RC_PHY_OFDM, kbps100 * 100, info->pkt_len, 0, false);
    info->txpower[slot] = MAX_RATE_POWER;
}

int yvak_ath_send(const unsigned char *frame, int length, int is_data) {
    struct ath_hw *ah = g.ah;
    if (!g.ready || !ah->curchan || length < 24 || length > MAX_FRAME) return 0;
    if (g.tx_count == YVAK_ATH_TX_SLOTS) { yvak_ath_reap(); if (g.tx_count == YVAK_ATH_TX_SLOTS) return 0; }
    const unsigned slot = (g.tx_head + g.tx_count) % YVAK_ATH_TX_SLOTS, at = slot * YVAK_ATH_BUF;
    u8 *desc = (u8 *)g.mem.tx + at, *data = desc + 256;
    memset(desc, 0, 256);
    memcpy(data, frame, length);
    struct ath_tx_info info;
    memset(&info, 0, sizeof info);
    info.qcu = QUEUE; info.is_first = info.is_last = true;
    info.type = ATH9K_PKT_TYPE_NORMAL; info.keytype = ATH9K_KEY_TYPE_CLEAR; info.keyix = ATH9K_TXKEYIX_INVALID;
    info.flags = ATH9K_TXDESC_INTREQ | (frame[4] & 1 ? ATH9K_TXDESC_NOACK : 0);
    info.buf_addr[0] = g.mem.tx_phys + at + 256; info.buf_len[0] = length; info.pkt_len = length + FCS;
    info.dur_update = true;
    if (is_data) {
        int at_rate = g_rate.now;
        static const u8 TRIES[4] = { 3, 2, 2, 4 };
        for (int i = 0; i < 4; ++i) { set_rate(&info, i, OFDM[at_rate].code, OFDM[at_rate].kbps100, TRIES[i]); at_rate = i == 2 ? 0 : max(at_rate - 1, 0); }
    } else if (IS_CHAN_5GHZ(ah->curchan)) set_rate(&info, 0, OFDM[0].code, OFDM[0].kbps100, 7);
    else set_rate(&info, 0, CCK_1M, 10, 7);
    ath9k_hw_set_txdesc(ah, desc, &info);
    __asm__ volatile("sfence" ::: "memory");
    ath9k_hw_puttxbuf(ah, QUEUE, g.mem.tx_phys + at);
    ++g.tx_count;
    return 1;
}

void yvak_ath_reap(void) {
    if (!g.ready || !g.ah->curchan) return;
    for (int i = 0; i < YVAK_ATH_TXS; ++i) {
        struct ath_tx_status ts;
        memset(&ts, 0, sizeof ts);
        int r = ath9k_hw_txprocdesc(g.ah, 0, &ts);
        if (r == -EINPROGRESS) break;
        if (r || ts.qid != QUEUE || !g.tx_count) continue;
        // Управляющие кадры идут на самой низкой скорости и в выборе скорости не участвуют.
        const struct ar9003_txc *d = (const void *)((u8 *)g.mem.tx + g.tx_head * YVAK_ATH_BUF);
        const bool data = (((const u8 *)d)[256] & 0x0c) == 0x08, failed = ts.ts_status & ATH9K_TXERR_MASK;
        if (data) rate_note(!failed && !ts.ts_rateindex && !ts.ts_longretry);
        ++g.stats.tx; g.stats.tx_failed += failed; g.stats.tx_retries += ts.ts_longretry;
        g.tx_head = (g.tx_head + 1) % YVAK_ATH_TX_SLOTS; --g.tx_count;
    }
}

void yvak_ath_maintain(void) {
    struct ath_hw *ah = g.ah;
    if (!g.ready || !ah->curchan || g.scanning) return;
    unsigned long now = yvak_ath_ms();
    bool longcal = now - g.last_long_cal >= LONG_CAL_MS;
    if (longcal) g.last_long_cal = now;
    ath9k_hw_ani_monitor(ah, ah->curchan);
    if (longcal || !g.cal_done) g.cal_done = ath9k_hw_calibrate(ah, ah->curchan, ah->rxchainmask, longcal) > 0;
}

void yvak_ath_get_stats(struct yvak_ath_stats *out) {
    *out = g.stats;
    out->queued = g.tx_count;
    out->noise = g.ah ? g.ah->noise : 0;
    out->rate_kbps = OFDM[g_rate.now].kbps100 * 100;
}
