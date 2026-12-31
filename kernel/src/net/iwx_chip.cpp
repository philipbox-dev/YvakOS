// ЫвакОС - чип Intel Wi-Fi 6 AX201 (802.11a/g, 2,4 и 5 ГГц).
//
// Последовательности по OpenBSD iwx(4) (Stefan Sperling и другие, лицензия ISC). Прошивку чип
// забирает из памяти сам: ему отдают адреса кусков, загрузчик проверяет подпись и запускает.
// Дальше всё делается командами: каналы, поиск, учётная запись точки, очередь передачи.
//
// Прерываний нет, кольца опрашиваются. Ответы на команды ждём на месте, а кадры, пришедшие
// тем временем, складываются в очередь: Station нельзя звать изнутри самой себя.
// CCMP считает Station, ключи в чип не отдаются. Скорость данных выбирает прошивка.
#include "iwx_chip.hpp"
#include "iwx_reg.hpp"
#include "../lib/klog.hpp"

namespace yvak::net::iwx {
using namespace reg;
namespace {
constexpr int COMMAND_QUEUE = 0, RING = 256, SLOTS = 64, SLOT = 2048, PAYLOAD_AT = 128, PAGE = 4096;
constexpr int BUFFERS = 512, BUFFER = 4096, BUFFER_PARTS = 8, SECTIONS = 64, SECTION_MAX = 32768, REPLY_MAX = 1024;
constexpr int RX_SIZE_CODE = 9, TX_SIZE_CODE = 5;    // log2(512) и log2(256) - 3
constexpr int COMMAND_MS = 1000, ALIVE_MS = 2000, FEED_MS = 300, INIT_MS = 2000, SCAN_MS = 1000, HEAR_MS = 350, STUCK_MS = 5000;
constexpr int DEFER = 64, FRAME_MAX = 2400, HEADER = 24, CHANNELS_MAX = 51, BOOT_TRIES = 2;
constexpr int DWELL_ACTIVE = 10, DWELL_PASSIVE = 110, DWELL_BUDGET = 300, PROTECT_TU = 900, MPDU_MAX = 2346;
constexpr u32 ALL = 0xffffffff, UMAC_PRPH = 0x300000, MAC_ADDRESS = 0x380, TABLES_FROM = 0x400000, STATION = 0;
constexpr u8 FROM_CHIP = 0x80;                       // в номере очереди: чип прислал сам, это не ответ
constexpr u8 NVM_CHANNELS[CHANNELS_MAX] = {
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
    36, 40, 44, 48, 52, 56, 60, 64, 68, 72, 76, 80, 84, 88, 92, 96, 100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144,
    149, 153, 157, 161, 165, 169, 173, 177, 181,
};
constexpr int CHANNELS_2G = 14;
constexpr int id(int group, int code) { return group << 8 | code; }

struct Dma { u8* v = nullptr; u64 p = 0; };
struct Section { const u8* data = nullptr; int size = 0; };
struct Deferred { int length = 0, dbm = 0; u8 data[FRAME_MAX]; };

Bus bus;
const char* fault = "не включали";
Stats counters;

// Из файла прошивки: куски для двух процессоров, страницы, загрузчик.
Section sections[SECTIONS], loader;
int lmacCount = 0, umacCount = 0, pagingCount = 0;
u8 fileTx = 0, fileRx = 0;

// Из карты.
u8 mac[6];
u8 txChains = 0, rxChains = 0;
u8 channels[CHANNELS_MAX];
bool barred[CHANNELS_MAX];                           // сняты правилами страны, по номеру в NVM_CHANNELS
int channelCount = 0;
bool fiveGHz = false, countryRules = false;

// Память для чипа.
Dma context, scratch, info, freeRing, usedRing, rxStatus, buffers[BUFFER_PARTS], commandRing, commandBuffer, dataRing, byteCounts, slots, loaderCopy, images[SECTIONS];

bool up = false, crashed = false, reported = false, alive = false, askedBuffers = false, initDone = false, scanDone = false, pnvmDone = false;
int rxAt = 0;
u16 commandHw = 0, dataHw = 0, tailHw = 0;           // счётчики чипа, место в кольце - младшие 8 бит
u64 sentAt = 0;
u32 lmacTable = 0, umacTable = 0, skuIds[3];

struct Reply { bool waiting = false, done = false, refused = false; u8 code = 0, index = 0; int size = 0; u8 data[REPLY_MAX]; } reply;

// Что сейчас заведено в прошивке: порядок снятия обратный.
struct { bool phy, mac, binding, station, queue; } have;
int dataQueue = 0, tuned = 1;
bool associated = false, protectDue = false, wantBeacon = false;
int tlcRate10 = 10;
struct Target { u8 bssid[6]; u16 interval, capability; u8 dtimCount, dtimPeriod; u64 tsf; u32 heardAt; } target;

Deferred deferred[DEFER];
int deferHead = 0, deferCount = 0;

// ---------------- Регистры ----------------
u32 rd(u32 r) { return bus.read(r); }
void wr(u32 r, u32 v) { bus.write(r, v); }
void set(u32 r, u32 m) { wr(r, rd(r) | m); }
void clear(u32 r, u32 m) { wr(r, rd(r) & ~m); }
void wr64(u32 r, u64 v) { wr(r, (u32)v); wr(r + 4, (u32)(v >> 32)); }
template <class F> bool until(F done, int tries, int us = 10) {
    for (int i = 0; i < tries; ++i) { if (done()) return true; bus.delay(us); }
    return done();
}
bool fail(const char* why) { fault = why; klog::f("iwx: %s\n", why); return false; }

bool lock() {
    set(IWX_CSR_GP_CNTRL, IWX_CSR_GP_CNTRL_REG_FLAG_MAC_ACCESS_REQ);
    bus.delay(2);
    return until([] {
        return (rd(IWX_CSR_GP_CNTRL) & (IWX_CSR_GP_CNTRL_REG_FLAG_MAC_CLOCK_READY | IWX_CSR_GP_CNTRL_REG_FLAG_GOING_TO_SLEEP)) == IWX_CSR_GP_CNTRL_REG_VAL_MAC_ACCESS_EN;
    }, 15000);
}
void unlock() { clear(IWX_CSR_GP_CNTRL, IWX_CSR_GP_CNTRL_REG_FLAG_MAC_ACCESS_REQ); }
u32 innerAddress(u32 a) { return ((a + UMAC_PRPH) & 0xffffff) | 3u << 24; }
u32 innerRead(u32 a) { wr(IWX_HBUS_TARG_PRPH_RADDR, innerAddress(a)); return rd(IWX_HBUS_TARG_PRPH_RDAT); }
void innerWrite(u32 a, u32 v) { wr(IWX_HBUS_TARG_PRPH_WADDR, innerAddress(a)); wr(IWX_HBUS_TARG_PRPH_WDAT, v); }

// ---------------- Питание ----------------
// Карту мог держать процессор управления (AMT): забираем её себе.
bool takeOver() {
    auto ready = [] {
        set(IWX_CSR_HW_IF_CONFIG_REG, IWX_CSR_HW_IF_CONFIG_REG_BIT_NIC_READY);
        if (!until([] { return rd(IWX_CSR_HW_IF_CONFIG_REG) & IWX_CSR_HW_IF_CONFIG_REG_BIT_NIC_READY; }, 5)) return false;
        set(IWX_CSR_MBOX_SET_REG, IWX_CSR_MBOX_SET_REG_OS_ALIVE);
        return true;
    };
    if (ready()) return true;
    set(IWX_CSR_DBG_LINK_PWR_MGMT_REG, IWX_CSR_RESET_LINK_PWR_MGMT_DISABLED);
    bus.delay(1000);
    for (int i = 0; i < 10; ++i) {
        set(IWX_CSR_HW_IF_CONFIG_REG, IWX_CSR_HW_IF_CONFIG_REG_PREPARE);
        if (until(ready, i ? 1 : 150, 1000)) return true;
        bus.delay(25000);
    }
    return false;
}

void reset() { set(IWX_CSR_RESET, IWX_CSR_RESET_REG_FLAG_SW_RESET); bus.delay(5000); }

bool powerUp() {
    set(IWX_CSR_GIO_CHICKEN_BITS, IWX_CSR_GIO_CHICKEN_BITS_REG_BIT_L1A_NO_L0S_RX);
    set(IWX_CSR_DBG_HPET_MEM_REG, IWX_CSR_DBG_HPET_MEM_REG_VAL);
    set(IWX_CSR_HW_IF_CONFIG_REG, IWX_CSR_HW_IF_CONFIG_REG_BIT_HAP_WAKE_L1A);
    set(IWX_CSR_GIO_REG, IWX_CSR_GIO_REG_VAL_L0S_DISABLED);
    set(IWX_CSR_GP_CNTRL, IWX_CSR_GP_CNTRL_REG_FLAG_INIT_DONE);
    return until([] { return rd(IWX_CSR_GP_CNTRL) & IWX_CSR_GP_CNTRL_REG_FLAG_MAC_CLOCK_READY; }, 2500);
}

void quiet() { wr(IWX_CSR_INT_MASK, 0); wr(IWX_CSR_INT, ALL); wr(IWX_CSR_FH_INT_STATUS, ALL); }

void halt() {
    quiet();
    if (lock()) {
        innerWrite(IWX_RFH_RXF_DMA_CFG_GEN3, 0);
        until([] { return innerRead(IWX_RFH_GEN_STATUS_GEN3) & IWX_RXF_DMA_IDLE; }, 1000);
    }
    unlock();
    set(IWX_CSR_DBG_LINK_PWR_MGMT_REG, IWX_CSR_RESET_LINK_PWR_MGMT_DISABLED);
    set(IWX_CSR_HW_IF_CONFIG_REG, IWX_CSR_HW_IF_CONFIG_REG_PREPARE | IWX_CSR_HW_IF_CONFIG_REG_ENABLE_PME);
    bus.delay(1000);
    clear(IWX_CSR_DBG_LINK_PWR_MGMT_REG, IWX_CSR_RESET_LINK_PWR_MGMT_DISABLED);
    bus.delay(5000);
    set(IWX_CSR_RESET, IWX_CSR_RESET_REG_FLAG_STOP_MASTER);
    until([] { return rd(IWX_CSR_RESET) & IWX_CSR_RESET_REG_FLAG_MASTER_DISABLED; }, 100, 1);
    clear(IWX_CSR_GP_CNTRL, IWX_CSR_GP_CNTRL_REG_FLAG_INIT_DONE);
    reset();
    quiet();
    memset(&have, 0, sizeof have);
    associated = protectDue = wantBeacon = false;
}

// ---------------- Прошивка: разбор файла ----------------
bool parseFirmware(const u8* f, int size) {
    iwx_tlv_ucode_header h;
    constexpr int HEAD = sizeof h;
    if (size < HEAD) return false;
    memcpy(&h, f, sizeof h);
    if (h.zero || h.magic != IWX_TLV_UCODE_MAGIC) return false;
    int part = 0, count = 0;                         // 0 и 1: процессоры, 2: страницы
    int counts[3] = {};
    loader = Section{};
    fileTx = fileRx = 0;
    for (int at = HEAD; at + 8 <= size;) {
        u32 type, length;
        memcpy(&type, f + at, 4); memcpy(&length, f + at + 4, 4);
        at += 8;
        if (length > (u32)(size - at)) return false;
        const u8* p = f + at;
        const int n = (int)length;
        at += (n + 3) & ~3;
        if (type == IWX_UCODE_TLV_IML) loader = { p, n };
        else if (type == IWX_UCODE_TLV_PHY_SKU && n == 4) {
            u32 v;
            memcpy(&v, p, 4);
            fileTx = (u8)((v & IWX_FW_PHY_CFG_TX_CHAIN) >> IWX_FW_PHY_CFG_TX_CHAIN_POS);
            fileRx = (u8)((v & IWX_FW_PHY_CFG_RX_CHAIN) >> IWX_FW_PHY_CFG_RX_CHAIN_POS);
        } else if (type == IWX_UCODE_TLV_SEC_RT) {
            if (n < 4) return false;
            u32 to;
            memcpy(&to, p, 4);
            if (to == IWX_CPU1_CPU2_SEPARATOR_SECTION || to == IWX_PAGING_SEPARATOR_SECTION) { if (++part > 2) return false; continue; }
            if (count == SECTIONS || n - 4 > SECTION_MAX) return false;
            sections[count++] = { p + 4, n - 4 };
            ++counts[part];
        }
    }
    lmacCount = counts[0]; umacCount = counts[1]; pagingCount = counts[2];
    return part == 2 && lmacCount && umacCount && loader.size > 0 && fileTx && fileRx;
}

// ---------------- Приём и уведомления ----------------
u8* bufferAt(int i) { return buffers[i / (BUFFERS / BUFFER_PARTS)].v + i % (BUFFERS / BUFFER_PARTS) * BUFFER; }
u64 bufferPhys(int i) { return buffers[i / (BUFFERS / BUFFER_PARTS)].p + (u64)(i % (BUFFERS / BUFFER_PARTS)) * BUFFER; }

// Прошивка просит буферы, как только запустилась: до этого она про кольцо не знает.
void feed() {
    askedBuffers = true;
    iwx_rx_transfer_desc* d = reinterpret_cast<iwx_rx_transfer_desc*>(freeRing.v);
    for (int i = 0; i < BUFFERS; ++i) { d[i].rbid = (u16)i; d[i].addr = bufferPhys(i); }
    asm volatile("" ::: "memory");
    wr(IWX_RFH_Q0_FRBDCB_WIDX_TRG, 8);
}

void defer(const u8* f, int n, int dbm) {
    if (deferCount == DEFER || n > FRAME_MAX) return;
    Deferred& d = deferred[(deferHead + deferCount++) % DEFER];
    memcpy(d.data, f, (usize)n); d.length = n; d.dbm = dbm;
}

// Часы и расписание точки: прошивка просит их при входе.
void onTargetBeacon(const u8* f, int n, u32 when) {
    memcpy(&target.tsf, f + 24, 8);
    const u16 every = (u16)(f[32] | f[33] << 8);
    if (every) target.interval = every;
    target.capability = (u16)(f[34] | f[35] << 8);
    target.heardAt = when;
    for (int at = 36; at + 2 <= n; at += 2 + f[at + 1]) {
        if (at + 2 + f[at + 1] > n) break;
        if (f[at] == 5 && f[at + 1] >= 2) { target.dtimCount = f[at + 2]; if (f[at + 3]) target.dtimPeriod = f[at + 3]; }
    }
    wantBeacon = false;
}

void onFrame(const u8* body, int size) {
    iwx_rx_mpdu_desc d;
    constexpr int HEAD = sizeof d;
    if (size < HEAD) return;
    memcpy(&d, body, sizeof d);
    constexpr u32 GOOD = IWX_RX_MPDU_RES_STATUS_CRC_OK | IWX_RX_MPDU_RES_STATUS_OVERRUN_OK;
    if ((d.status & GOOD) != GOOD) { ++counters.bad; return; }
    int n = d.mpdu_len;
    if (n > size - HEAD || n < HEADER || n > FRAME_MAX) return;
    if (d.v3.channel != tuned) return;               // услышан на прежнем канале, пока карта переходила
    static u8 frame[FRAME_MAX];
    memcpy(frame, body + HEAD, (usize)n);
    const bool sealed = frame[1] & 0x40;
    if (d.mac_flags2 & IWX_RX_MPDU_MFLG2_PAD) {
        int header = (frame[0] & 0x8c) == 0x88 ? HEADER + 2 : HEADER;
        if ((d.status & IWX_RX_MPDU_RES_STATUS_SEC_ENC_MSK) == IWX_RX_MPDU_RES_STATUS_SEC_CCM_ENC) header += 8;
        if (n < header + 2) return;
        n -= 2;
        memmove(frame + header, frame + header + 2, (usize)(n - header));
    }
    // Хвост, который чип не убрал. Подпись CCMP нужна нам самим, лишняя только контрольная сумма.
    int tail = (d.mac_flags1 & IWX_RX_MPDU_MFLG1_MIC_CRC_LEN_MASK) >> IWX_RX_MPDU_MFLG1_MIC_CRC_LEN_SHIFT;
    if (sealed && tail >= 8) tail -= 8;
    n -= tail;
    if (n < HEADER) return;
    ++counters.received;
    const int a = d.v3.energy_a ? -(int)d.v3.energy_a : -256, b = d.v3.energy_b ? -(int)d.v3.energy_b : -256;
    if (frame[0] == 0x80 && n >= 36 && !memcmp(frame + 16, target.bssid, 6)) onTargetBeacon(frame, n, d.v3.gp2_on_air_rise);
    defer(frame, n, a > b ? a : b);
}

iwx_tfh_tfd& descriptor(Dma& ring, int i) { return reinterpret_cast<iwx_tfh_tfd*>(ring.v)[i]; }
u16& byteCount(int i) { return reinterpret_cast<u16*>(byteCounts.v)[i]; }

// Прошивка называет первое место, которое ещё не отправлено.
void release(u16 to) {
    if ((u16)(to - tailHw) > (u16)(dataHw - tailHw)) return;
    for (; tailHw != to; ++tailHw) {
        const int i = tailHw % RING;
        iwx_tfh_tfd& d = descriptor(dataRing, i);
        memset(&d.tbs[1], 0, sizeof d - __builtin_offsetof(iwx_tfh_tfd, tbs) - sizeof d.tbs[0]);
        d.num_tbs = 1;
        byteCount(i) = 0;
    }
    sentAt = nowMs();
}

void onSent(int queue, const u8* body, int size) {
    iwx_tx_resp r;
    if (queue != dataQueue || !have.queue || size < (int)sizeof r + 4) return;
    memcpy(&r, body, sizeof r);
    if (r.frame_count != 1) return;
    u32 next;
    memcpy(&next, body + sizeof r, 4);
    if (next > 0xffff) return;
    const u32 status = r.status.status & IWX_TX_STATUS_MSK;
    const bool lost = status != IWX_TX_STATUS_SUCCESS && status != IWX_TX_STATUS_DIRECT_DONE;
    counters.retries += r.failure_frame; counters.failed += lost;
    release((u16)next);
}

void onAlive(const u8* body, int size) {
    iwx_alive_resp_v6 a;
    if (size < (int)sizeof a) { klog::f("iwx: запуск, ответ %d байт\n", size); return; }
    memcpy(&a, body, sizeof a);
    lmacTable = a.lmac_data[0].dbg_ptrs.error_event_table_ptr;
    umacTable = a.umac_data.dbg_ptrs.error_info_addr;
    memcpy(skuIds, a.sku_id.data, sizeof skuIds);
    if (a.status == IWX_ALIVE_STATUS_OK) alive = true;
    else klog::f("iwx: прошивка отказалась запускаться, код %x\n", a.status);
}

void onRate(const u8* body, int size) {
    iwx_tlc_update_notif t;
    if (size < (int)sizeof t) return;
    memcpy(&t, body, sizeof t);
    if (!(t.flags & IWX_TLC_NOTIF_FLAG_RATE)) return;
    static constexpr u16 CCK[] = { 10, 20, 55, 110 }, OFDM[] = { 60, 90, 120, 180, 240, 360, 480, 540 };
    const u32 kind = t.rate & IWX_RATE_MCS_MOD_TYPE_MSK, code = t.rate & IWX_RATE_LEGACY_RATE_MSK;
    if (kind == IWX_RATE_MCS_CCK_MSK) tlcRate10 = CCK[code & 3];
    else if (kind == IWX_RATE_MCS_LEGACY_OFDM_MSK) tlcRate10 = OFDM[code];
}

void onPacket(const u8* b) {
    iwx_rx_packet h;
    memcpy(&h, b, sizeof h);
    int size = (int)(h.len_n_flags & IWX_FH_RSCSR_FRAME_SIZE_MSK) - (int)sizeof h.hdr;     // длина считает и свой заголовок
    if (h.len_n_flags == IWX_FH_RSCSR_FRAME_INVALID || size < 0 || size > BUFFER - (int)sizeof h) return;
    const u8* body = b + sizeof h;
    const int queue = h.hdr.qid & ~FROM_CHIP, code = h.hdr.code;
    if (!queue && !h.hdr.idx && !h.hdr.flags && !code) return;
    const int group = (h.hdr.flags & ~IWX_CMD_FAILED_MSK) == IWX_LONG_GROUP ? 0 : h.hdr.flags & ~IWX_CMD_FAILED_MSK;

    if (h.hdr.qid == COMMAND_QUEUE && reply.waiting && h.hdr.idx == reply.index && (code == reply.code || code == IWX_REPLY_ERROR)) {
        reply.waiting = false; reply.done = true;
        reply.refused = (h.hdr.flags & IWX_CMD_FAILED_MSK) || code != reply.code;
        reply.size = size < REPLY_MAX ? size : REPLY_MAX;
        memcpy(reply.data, body, (usize)reply.size);
    }
    switch (id(group, code)) {
    case IWX_ALIVE: onAlive(body, size); break;
    case IWX_REPLY_RX_MPDU_CMD: onFrame(body, size); break;
    case IWX_TX_CMD: onSent(queue, body, size); break;
    case IWX_INIT_COMPLETE_NOTIF: initDone = true; break;
    case IWX_SCAN_COMPLETE_UMAC: scanDone = true; break;
    case id(IWX_REGULATORY_AND_NVM_GROUP, IWX_PNVM_INIT_COMPLETE): pnvmDone = true; break;
    case id(IWX_DATA_PATH_GROUP, IWX_TLC_MNG_UPDATE_NOTIF): onRate(body, size); break;
    case id(IWX_PHY_OPS_GROUP, IWX_CT_KILL_NOTIFICATION): klog::f("iwx: карта перегрелась\n"); break;
    case id(IWX_MAC_CONF_GROUP, IWX_SESSION_PROTECTION_NOTIF): {
        iwx_session_prot_notif n;
        if (size < (int)sizeof n) break;
        memcpy(&n, body, sizeof n);
        if (!n.start && have.queue && !associated) protectDue = true;      // вход ещё идёт, а время вышло
        break;
    }
    case IWX_REPLY_ERROR: {
        iwx_error_resp e;
        if (size < (int)sizeof e) break;
        memcpy(&e, body, sizeof e);
        klog::f("iwx: прошивка не приняла команду %x, ошибка %x\n", e.cmd_id, e.error_type);
        break;
    }
    }
}

void notifications() {
    const int to = *reinterpret_cast<volatile u16*>(rxStatus.v) & (BUFFERS - 1);
    if (to == rxAt) return;
    asm volatile("" ::: "memory");
    const volatile iwx_rx_completion_desc* used = reinterpret_cast<iwx_rx_completion_desc*>(usedRing.v);
    while (rxAt != to) {
        // Буфер назван в списке готовых. Возвращаются они по порядку, номер лишь сверяем.
        const int named = used[rxAt].rbid;
        onPacket(bufferAt(named < BUFFERS ? named : rxAt));
        rxAt = (rxAt + 1) % BUFFERS;
    }
    wr(IWX_RFH_Q0_FRBDCB_WIDX_TRG, (u32)((to ? to : BUFFERS) - 1) & ~7u);
}

// Что прошивка записала о своём падении. По этим числам неисправность ищут на чужой машине.
void autopsy(u32 interrupt) {
    if (reported) return;
    reported = true;
    klog::f("iwx: прошивка упала, прерывание %x, состояние %x\n", interrupt, rd(IWX_CSR_GP_CNTRL));
    if (!lock()) { unlock(); return; }
    const struct { const char* name; u32 at; } TABLES[] = { { "lmac", lmacTable }, { "umac", umacTable } };
    for (const auto& t : TABLES) {
        if (t.at < TABLES_FROM) continue;
        u32 w[14];
        wr(IWX_HBUS_TARG_MEM_RADDR, t.at);
        for (u32& x : w) x = rd(IWX_HBUS_TARG_MEM_RDAT);
        klog::f("iwx: %s %x, ошибка %x, %x %x %x %x %x, данные %x %x %x, %x %x %x\n", t.name, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8], w[9], w[10], w[11], w[13]);
    }
    unlock();
}

void pump() {
    const u32 a = rd(IWX_CSR_INT);
    if (a == ALL || (a & 0xfffffff0) == 0xa5a5a5a0) { crashed = true; return; }
    if (a) wr(IWX_CSR_INT, a);
    if (a & IWX_CSR_INT_BIT_FH_RX) wr(IWX_CSR_FH_INT_STATUS, IWX_CSR_FH_INT_RX_MASK);
    if (a & IWX_CSR_INT_BIT_ALIVE) feed();
    if (a & (IWX_CSR_INT_BIT_SW_ERR | IWX_CSR_INT_BIT_HW_ERR)) { autopsy(a); crashed = true; }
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
void describe(iwx_tfh_tfd& d, int parts, const u64* p, const int* n) {
    memset(&d, 0, sizeof d);
    for (int i = 0; i < parts; ++i) { d.tbs[i].tb_len = (u16)n[i]; d.tbs[i].addr = p[i]; }
    d.num_tbs = (u16)parts;
}

// Ответ остаётся в reply. Группу 0 новая прошивка не принимает, эти команды переехали в группу 1.
bool command(int what, const void* data, int size, int version = 0) {
    iwx_cmd_header_wide h;
    constexpr int HEAD = sizeof h;
    if (crashed || size > PAGE - HEAD) return false;
    memset(&h, 0, sizeof h);
    h.opcode = (u8)what; h.group_id = (u8)(what >> 8 ? what >> 8 : IWX_LONG_GROUP);
    h.idx = (u8)commandHw; h.qid = COMMAND_QUEUE; h.length = (u16)size; h.version = (u8)version;
    memcpy(commandBuffer.v, &h, sizeof h);
    memcpy(commandBuffer.v + HEAD, data, (usize)size);
    const int total = HEAD + size, first = total < IWX_FIRST_TB_SIZE ? total : IWX_FIRST_TB_SIZE;
    const u64 p[2] = { commandBuffer.p, commandBuffer.p + IWX_FIRST_TB_SIZE };
    const int n[2] = { first, total - first };
    describe(descriptor(commandRing, commandHw % RING), n[1] ? 2 : 1, p, n);
    reply.waiting = true; reply.done = reply.refused = false; reply.size = 0;
    reply.code = h.opcode; reply.index = h.idx;
    asm volatile("" ::: "memory");
    ++commandHw;
    wr(IWX_HBUS_TARG_WRPTR, (u32)COMMAND_QUEUE << IWX_HBUS_TARG_WRPTR_Q_SHIFT | commandHw);
    if (!waitFor(reply.done, COMMAND_MS)) {
        klog::f("iwx: команда %x осталась без ответа\n", what);
        if (!crashed) autopsy(0);
        return !(crashed = true);
    }
    if (reply.refused) klog::f("iwx: команда %x отклонена\n", what);
    return !reply.refused;
}
template <class T> bool command(int what, const T& data, int version = 0) { return command(what, &data, (int)sizeof data, version); }

// Команды, которые отвечают числом.
template <class T> bool answered(int what, const T& data, u32 mask, u32 good) {
    if (!command(what, data) || reply.size < 4) return false;
    u32 v;
    memcpy(&v, reply.data, 4);
    if ((v & mask) == good) return true;
    klog::f("iwx: команда %x, ответ %x\n", what, v);
    return false;
}

// ---------------- Запуск прошивки ----------------
void fillContext() {
    memset(scratch.v, 0, sizeof(iwx_prph_scratch));
    iwx_prph_scratch& s = *reinterpret_cast<iwx_prph_scratch*>(scratch.v);
    s.ctrl_cfg.version.mac_id = (u16)rd(IWX_CSR_HW_REV);
    s.ctrl_cfg.version.size = sizeof s / 4;
    s.ctrl_cfg.control.control_flags = IWX_PRPH_SCRATCH_RB_SIZE_4K | IWX_PRPH_SCRATCH_MTR_MODE | (IWX_PRPH_MTR_FORMAT_256B & IWX_PRPH_SCRATCH_MTR_FORMAT) |
                                       IWX_PRPH_SCRATCH_IMR_DEBUG_EN;
    s.ctrl_cfg.rbd_cfg.free_rbd_addr = freeRing.p;
    // Копируем при каждом запуске: страницы прошивка меняет, пока работает.
    for (int i = 0; i < lmacCount + umacCount + pagingCount; ++i) {
        memcpy(images[i].v, sections[i].data, (usize)sections[i].size);
        if (i < lmacCount) s.dram.lmac_img[i] = images[i].p;
        else if (i < lmacCount + umacCount) s.dram.umac_img[i - lmacCount] = images[i].p;
        else s.dram.virtual_img[i - lmacCount - umacCount] = images[i].p;
    }
    memcpy(loaderCopy.v, loader.data, (usize)loader.size);

    memset(info.v, 0, PAGE);
    memset(context.v, 0, PAGE);
    iwx_context_info_gen3& c = *reinterpret_cast<iwx_context_info_gen3*>(context.v);
    c.prph_info_base_addr = info.p;
    c.prph_scratch_base_addr = scratch.p;
    c.prph_scratch_size = sizeof s;
    c.cr_head_idx_arr_base_addr = rxStatus.p;
    c.tr_tail_idx_arr_base_addr = info.p + PAGE / 2;
    c.cr_tail_idx_arr_base_addr = info.p + 3 * PAGE / 4;
    c.mtr_base_addr = commandRing.p;
    c.mcr_base_addr = usedRing.p;
    c.mtr_size = TX_SIZE_CODE;
    c.mcr_size = RX_SIZE_CODE;
}

void clearRings() {
    memset(rxStatus.v, 0, PAGE);
    memset(usedRing.v, 0, BUFFERS * sizeof(iwx_rx_completion_desc));
    memset(commandRing.v, 0, RING * sizeof(iwx_tfh_tfd));
    memset(&have, 0, sizeof have);
    rxAt = 0; commandHw = 0;
    deferHead = deferCount = 0;
    reply.waiting = reply.done = false;
    lmacTable = umacTable = 0;
    crashed = reported = alive = askedBuffers = initDone = pnvmDone = false;
    associated = protectDue = wantBeacon = false;
}

bool tellWhy(const char* why) {
    u32 load = 0, one = 0, two = 0;
    if (lock()) { load = innerRead(IWX_UREG_UCODE_LOAD_STATUS); one = innerRead(IWX_UMAG_SB_CPU_1_STATUS); two = innerRead(IWX_UMAG_SB_CPU_2_STATUS); }
    unlock();
    klog::f("iwx: чип %x, радио %x, прерывание %x, состояние %x, загрузка %x, процессоры %x %x\n",
            rd(IWX_CSR_HW_REV), rd(IWX_CSR_HW_RF_ID), rd(IWX_CSR_INT), rd(IWX_CSR_GP_CNTRL), load, one, two);
    return fail(why);
}

bool boot() {
    if (!takeOver()) return fail("карту держит процессор управления");
    reset();
    if (!powerUp()) return fail("карта не включилась");
    // Чип по умолчанию ждёт MSI-X, тогда обычный регистр событий молчит.
    if (!lock()) { unlock(); return fail("карта не отдаёт управление"); }
    innerWrite(IWX_UREG_CHICK, IWX_UREG_CHICK_MSI_ENABLE);
    unlock();
    clearRings();
    quiet();
    wr(IWX_CSR_UCODE_DRV_GP1_CLR, IWX_CSR_UCODE_SW_BIT_RFKILL);
    wr(IWX_CSR_UCODE_DRV_GP1_CLR, IWX_CSR_UCODE_DRV_GP1_BIT_CMD_BLOCKED);
    wr(IWX_CSR_INT, ALL);
    if (!powerUp()) return fail("карта не включилась");
    wr(IWX_CSR_INT_COALESCING, (rd(IWX_CSR_INT_COALESCING) & ~0xffu) | IWX_HOST_INT_TIMEOUT_DEF);
    set(IWX_CSR_MAC_SHADOW_REG_CTRL, 0x800fffff);
    wr(IWX_CSR_INT_MASK, IWX_CSR_INT_BIT_ALIVE | IWX_CSR_INT_BIT_FH_RX);
    fillContext();
    asm volatile("" ::: "memory");
    wr64(IWX_CSR_CTXT_INFO_ADDR, context.p);
    wr64(IWX_CSR_IML_DATA_ADDR, loaderCopy.p);
    wr(IWX_CSR_IML_SIZE_ADDR, (u32)loader.size);
    set(IWX_CSR_CTXT_INFO_BOOT_CTRL, IWX_CSR_AUTO_FUNC_BOOT_ENA);
    if (!lock()) { unlock(); return fail("карта не отдаёт управление"); }
    innerWrite(IWX_UREG_CPU_INIT_RUN, 1);
    unlock();
    if (!waitFor(askedBuffers, FEED_MS) && !crashed) { klog::f("iwx: прошивка молчит, отдаю буферы без просьбы\n"); feed(); }
    if (!waitFor(alive, ALIVE_MS)) return tellWhy("прошивка не запустилась");
    wr(IWX_CSR_INT_MASK, IWX_CSR_INI_SET_MASK);
    if (!skuIds[0] && !skuIds[1] && !skuIds[2]) return true;
    // Этой карте файл PNVM не нужен, прошивка лишь ждёт, что ей об этом скажут.
    if (lock()) innerWrite(IWX_UREG_DOORBELL_TO_ISR6, IWX_UREG_DOORBELL_TO_ISR6_PNVM);
    unlock();
    if (!waitFor(pnvmDone, INIT_MS)) klog::f("iwx: прошивка не подтвердила работу без PNVM\n");
    return !crashed;
}

void takeChannels(const u8* flags, int count, bool rules) {
    const int n = count < CHANNELS_MAX ? count : CHANNELS_MAX;
    if (!rules) { channelCount = 0; fiveGHz = false; }
    for (int i = 0; i < n; ++i) {
        u32 f;
        memcpy(&f, flags + i * 4, 4);
        const bool good = f & IWX_NVM_CHANNEL_VALID;
        if (rules) { barred[i] = !good; continue; }
        barred[i] = false;
        if (!good || NVM_CHANNELS[i] == 14) continue;
        channels[channelCount++] = NVM_CHANNELS[i];
        if (i >= CHANNELS_2G) fiveGHz = true;
    }
}

// Память карты читает сама прошивка, нам остаётся спросить итог.
bool readCard() {
    iwx_nvm_get_info q{};
    if (!command(id(IWX_REGULATORY_AND_NVM_GROUP, IWX_NVM_GET_INFO), q) || reply.size < (int)sizeof(iwx_nvm_get_info_rsp)) return false;
    static iwx_nvm_get_info_rsp r;
    memcpy(&r, reply.data, sizeof r);
    txChains = (u8)(r.phy_sku.tx_chains & fileTx);
    rxChains = (u8)(r.phy_sku.rx_chains & fileRx);
    countryRules = r.regulatory.lar_enabled;
    const bool five = r.mac_sku.mac_sku_flags & IWX_NVM_MAC_SKU_FLAGS_BAND_5_2_ENABLED;
    takeChannels(reply.data + __builtin_offsetof(iwx_nvm_get_info_rsp, regulatory.channel_profile), five ? CHANNELS_MAX : CHANNELS_2G, false);

    auto address = [](u32 at) {
        const u32 a = rd(at), b = rd(at + 4);
        const u8 m[6] = { (u8)(a >> 24), (u8)(a >> 16), (u8)(a >> 8), (u8)a, (u8)(b >> 8), (u8)b };
        static constexpr u8 STUB[6] = { 0x02, 0xcc, 0xaa, 0xff, 0xee, 0x00 }, NONE[6] = {};
        if ((m[0] & 1) || !memcmp(m, STUB, 6) || !memcmp(m, NONE, 6)) return false;
        memcpy(mac, m, 6);
        return true;
    };
    // Сначала адрес от изготовителя ноутбука, потом заводской.
    const bool known = lock() && (address(MAC_ADDRESS + 8) || address(MAC_ADDRESS));
    unlock();
    return known && txChains && rxChains && channelCount;
}

bool begin() {
    iwx_init_extended_cfg_cmd c{};
    c.init_flags = IWX_INIT_NVM;
    iwx_nvm_access_complete_cmd done{};
    if (!command(id(IWX_SYSTEM_GROUP, IWX_INIT_EXTENDED_CFG_CMD), c) || !command(id(IWX_REGULATORY_AND_NVM_GROUP, IWX_NVM_ACCESS_COMPLETE), done) ||
        !waitFor(initDone, INIT_MS)) return tellWhy("прошивка не настроила радио");
    return true;
}

bool launch() {
    for (int i = 0; i < BOOT_TRIES; ++i) {
        if (boot() && begin()) return true;
        halt();
    }
    return false;
}

// ---------------- Настройка ----------------
bool sendCountry() {
    iwx_mcc_update_cmd c{};
    c.mcc = 'Z' << 8 | 'Z';                          // страна из памяти карты
    c.source_id = IWX_MCC_SOURCE_GET_CURRENT;
    if (!command(IWX_MCC_UPDATE_CMD, c)) return false;
    iwx_mcc_update_resp_v4 r;
    constexpr int HEAD = sizeof r;
    if (reply.size < HEAD) return false;
    memcpy(&r, reply.data, sizeof r);
    if (r.n_channels > (u32)(reply.size - HEAD) / 4) return false;
    takeChannels(reply.data + HEAD, (int)r.n_channels, true);
    klog::f("iwx: страна %c%c, каналов в правилах %u\n", r.mcc >> 8 ? r.mcc >> 8 : '-', r.mcc & 0xff ? r.mcc & 0xff : '-', r.n_channels);
    return true;
}

bool configure() {
    iwx_tx_ant_cfg_cmd antennas{};
    antennas.valid = txChains;
    iwx_bt_coex_cmd bt{};
    bt.mode = IWX_BT_COEX_WIFI;
    iwx_soc_configuration_cmd soc{};
    soc.flags = IWX_SOC_FLAGS_LTR_APPLY_DELAY_2500 << 2 | IWX_SOC_CONFIG_CMD_FLAGS_LOW_LATENCY;
    soc.latency = 12000;
    iwx_ltr_config_cmd ltr{};
    ltr.flags = IWX_LTR_CFG_FLAG_FEATURE_ENABLE;
    iwx_temp_report_ths_cmd heat{};                  // пустая: за перегревом следит прошивка
    iwx_device_power_cmd awake{};
    iwx_scan_config scan{};
    scan.tx_chains = txChains; scan.rx_chains = rxChains;
    iwx_beacon_filter_cmd every{};                   // маяки нужны все, по ним видно, что точка жива
    if (!command(IWX_TX_ANT_CONFIGURATION_CMD, antennas) || !command(IWX_BT_CONFIG, bt) ||
        !command(id(IWX_SYSTEM_GROUP, IWX_SOC_CONFIGURATION_CMD), soc) || (bus.ltr && !command(IWX_LTR_CONFIG, ltr)) ||
        !command(id(IWX_PHY_OPS_GROUP, IWX_TEMP_REPORTING_THRESHOLDS_CMD), heat) || !command(IWX_POWER_TABLE_CMD, awake)) return false;
    memset(barred, 0, sizeof barred);
    if (countryRules && !sendCountry()) return false;
    return command(id(IWX_LONG_GROUP, IWX_SCAN_CFG_CMD), scan) && command(IWX_REPLY_BEACON_FILTERING_CMD, every);
}

// ---------------- Канал, точка, очередь ----------------
bool band24() { return tuned <= CHANNELS_2G; }
u32 rateBits() { return band24() ? 0x0fff : 0x0ff0; }    // 1-11 и 6-54 Мбит/с

bool phyContext(int action) {
    iwx_phy_context_cmd_uhb c{};
    c.action = (u32)action;
    c.ci.channel = (u32)tuned;
    c.ci.band = band24() ? IWX_PHY_BAND_24 : IWX_PHY_BAND_5;
    c.ci.width = IWX_PHY_VHT_CHANNEL_MODE20;
    c.ci.ctrl_pos = IWX_PHY_VHT_CTRL_POS_1_BELOW;
    return command(IWX_PHY_CONTEXT_CMD, c);
}
bool receiveChains() {
    iwx_rlc_config_cmd c{};
    c.rlc.rx_chain_info = (u32)rxChains << IWX_PHY_RX_CHAIN_VALID_POS | 1u << IWX_PHY_RX_CHAIN_CNT_POS | 1u << IWX_PHY_RX_CHAIN_MIMO_CNT_POS;
    return command(id(IWX_DATA_PATH_GROUP, IWX_RLC_CONFIG_CMD), c, 2);
}

bool macContext(int action, int aid) {
    iwx_mac_ctx_cmd c;
    memset(&c, 0, sizeof c);
    c.action = (u32)action;
    if (action == IWX_FW_CTXT_ACTION_REMOVE) return command(IWX_MAC_CONTEXT_CMD, c);
    c.mac_type = IWX_FW_MAC_TYPE_BSS_STA;
    c.tsf_id = IWX_TSF_ID_A;
    memcpy(c.node_addr, mac, 6);
    memcpy(c.bssid_addr, target.bssid, 6);
    c.cck_rates = band24() ? 0x0f : 0;
    c.ofdm_rates = 0x15;                             // 6, 12 и 24 Мбит/с
    c.cck_short_preamble = band24() && (target.capability & 0x20) ? IWX_MAC_FLG_SHORT_PREAMBLE : 0;
    c.short_slot = !band24() || (target.capability & 0x400) ? IWX_MAC_FLG_SHORT_SLOT : 0;
    // Маяки пропускаем и после входа: по ним Station видит, что точка на месте.
    c.filter_flags = IWX_MAC_FILTER_ACCEPT_GRP | IWX_MAC_FILTER_IN_BEACON;
    static constexpr struct { u8 fifo, aifsn; u16 low, high, txop; } QUEUES[] = {
        { IWX_GEN2_EDCA_TX_FIFO_BE, 3, 15, 1023, 0 }, { IWX_GEN2_EDCA_TX_FIFO_BK, 7, 15, 1023, 0 },
        { IWX_GEN2_EDCA_TX_FIFO_VI, 2, 7, 15, 94 * 32 }, { IWX_GEN2_EDCA_TX_FIFO_VO, 2, 3, 7, 47 * 32 },
    };
    for (const auto& q : QUEUES) c.ac[q.fifo] = { q.low, q.high, q.aifsn, (u8)(1 << q.fifo), q.txop };
    const u32 untilDtim = (u32)target.dtimCount * target.interval * 1024;
    c.sta.is_assoc = aid ? 1 : 0;
    if (aid) {
        c.sta.dtim_time = target.heardAt + untilDtim;
        c.sta.dtim_tsf = target.tsf + untilDtim;
        c.sta.assoc_beacon_arrive_time = target.heardAt;
    }
    c.sta.bi = target.interval;
    c.sta.dtim_interval = (u32)target.interval * target.dtimPeriod;
    c.sta.listen_interval = 10;
    c.sta.assoc_id = (u32)aid;
    return command(IWX_MAC_CONTEXT_CMD, c);
}

bool bind(int action) {
    iwx_binding_cmd c{};
    c.action = (u32)action;
    c.macs[1] = c.macs[2] = IWX_FW_CTXT_INVALID;
    c.lmac_id = IWX_LMAC_24G_INDEX;                  // второй приёмник есть только у карт с двумя радио
    return answered(IWX_BINDING_CONTEXT_CMD, c, ALL, 0);
}

bool stationEntry(bool update, u32 flags = 0, u32 changed = IWX_STA_FLG_FAT_EN_MSK | IWX_STA_FLG_MIMO_EN_MSK) {
    iwx_add_sta_cmd c;
    memset(&c, 0, sizeof c);
    c.sta_id = STATION; c.station_type = IWX_STA_LINK;
    c.add_modify = update ? IWX_STA_MODE_MODIFY : 0;
    if (!update) memcpy(c.addr, target.bssid, 6);
    c.station_flags = flags; c.station_flags_msk = changed;
    return answered(IWX_ADD_STA, c, IWX_ADD_STA_STATUS_MASK, IWX_ADD_STA_SUCCESS);
}

bool openQueue() {
    memset(dataRing.v, 0, RING * sizeof(iwx_tfh_tfd));
    memset(byteCounts.v, 0, PAGE);
    iwx_scd_queue_cfg_cmd c;
    memset(&c, 0, sizeof c);
    c.operation = IWX_SCD_QUEUE_ADD;
    c.u.add.sta_mask = 1u << STATION;
    c.u.add.tid = IWX_MGMT_TID;
    c.u.add.cb_size = TX_SIZE_CODE;
    c.u.add.bc_dram_addr = byteCounts.p;
    c.u.add.tfdq_dram_addr = dataRing.p;
    iwx_tx_queue_cfg_rsp r;
    if (!command(id(IWX_DATA_PATH_GROUP, IWX_SCD_QUEUE_CONFIG_CMD), c) || reply.size < (int)sizeof r) return false;
    memcpy(&r, reply.data, sizeof r);
    if (r.queue_number == COMMAND_QUEUE || r.queue_number >= 512) return false;
    dataQueue = r.queue_number;
    dataHw = tailHw = r.write_pointer;
    return true;
}
bool closeQueue() {
    iwx_scd_queue_cfg_cmd c;
    memset(&c, 0, sizeof c);
    c.operation = IWX_SCD_QUEUE_REMOVE;
    c.u.remove.sta_mask = 1u << STATION;
    c.u.remove.tid = IWX_MGMT_TID;
    return command(id(IWX_DATA_PATH_GROUP, IWX_SCD_QUEUE_CONFIG_CMD), c);
}

// Пока идёт вход, прошивка не должна уходить с канала.
bool protect(int action) {
    iwx_session_prot_cmd c{};
    c.action = (u32)action;
    c.conf_id = IWX_SESSION_PROTECT_CONF_ASSOC;
    c.duration_tu = action == IWX_FW_CTXT_ACTION_ADD ? PROTECT_TU : 0;
    return command(id(IWX_MAC_CONF_GROUP, IWX_SESSION_PROTECTION_CMD), c);
}

bool flush() {
    iwx_tx_path_flush_cmd c{};
    c.sta_id = STATION; c.tid_mask = 0xffff;
    return stationEntry(true, IWX_STA_FLG_DRAIN_FLOW, IWX_STA_FLG_DRAIN_FLOW) && command(IWX_TXPATH_FLUSH, c) &&
           stationEntry(true, 0, IWX_STA_FLG_DRAIN_FLOW);
}

bool leave() {
    const bool was = associated;
    associated = protectDue = wantBeacon = false;
    bool ok = true;
    if (have.queue) {
        if (!was) ok = protect(IWX_FW_CTXT_ACTION_REMOVE);
        ok = ok && flush() && closeQueue();
        have.queue = false; tailHw = dataHw;
    }
    if (have.station) { iwx_rm_sta_cmd c{}; c.sta_id = STATION; ok = ok && command(IWX_REMOVE_STA, c); have.station = false; }
    if (have.binding) { ok = ok && bind(IWX_FW_CTXT_ACTION_REMOVE); have.binding = false; }
    if (have.mac) { ok = ok && macContext(IWX_FW_CTXT_ACTION_REMOVE, 0); have.mac = false; }
    if (have.phy) { ok = ok && phyContext(IWX_FW_CTXT_ACTION_REMOVE); have.phy = false; }
    if (!ok && !crashed) { klog::f("iwx: прежняя сеть не закрылась\n"); crashed = true; }
    return ok;
}

// ---------------- Радио для Station ----------------
bool allowed(int channel) {
    for (int i = 0; i < CHANNELS_MAX; ++i) if (NVM_CHANNELS[i] == channel) return !barred[i];
    return false;
}

// Без сети прошивка слушает эфир только поиском, поэтому канал слушаем поиском из одного канала.
bool listen() {
    static iwx_scan_req_umac_v17 c;
    static_assert(sizeof(iwx_scan_channel_params_v6) == sizeof(iwx_scan_channel_params_v7));
    memset(&c, 0, sizeof c);
    c.ooc_priority = IWX_SCAN_PRIORITY_EXT_6;
    iwx_scan_general_params_v11& g = c.scan_params.general_params;
    g.flags = IWX_UMAC_SCAN_GEN_FLAGS_V2_FORCE_PASSIVE | IWX_UMAC_SCAN_GEN_FLAGS_V2_PASS_ALL | IWX_UMAC_SCAN_GEN_FLAGS_V2_NTFY_ITER_COMPLETE |
              IWX_UMAC_SCAN_GEN_FLAGS_V2_ADAPTIVE_DWELL;
    g.adwell_default_social_chn = 10; g.adwell_default_2g = 2; g.adwell_default_5g = 8;
    g.adwell_max_budget = DWELL_BUDGET;
    g.scan_priority = IWX_SCAN_PRIORITY_EXT_6;
    for (int i = 0; i < IWX_SCAN_TWO_LMACS; ++i) { g.active_dwell[i] = DWELL_ACTIVE; g.passive_dwell[i] = DWELL_PASSIVE; }
    c.scan_params.periodic_params.schedule[0].iter_count = 1;

    // Заготовка запроса: при тихом поиске она не уходит в эфир, но прошивка её проверяет.
    iwx_scan_probe_req& q = c.scan_params.probe_params.preq;
    static constexpr u8 RATES_2G[] = { 1, 8, 0x82, 0x84, 0x8b, 0x96, 12, 18, 24, 36, 50, 4, 48, 72, 96, 108, 3, 1, 0 };
    static constexpr u8 RATES_5G[] = { 1, 8, 0x8c, 18, 0x98, 36, 0xb0, 72, 96, 108 };
    u8* b = q.buf;
    b[0] = 0x40;
    memset(b + 4, 0xff, 6); memcpy(b + 10, mac, 6); memset(b + 16, 0xff, 6);
    int n = HEADER + 2;                              // пустое имя сети
    q.mac_header.len = (u16)n;
    q.band_data[0].offset = (u16)n; q.band_data[0].len = sizeof RATES_2G; memcpy(b + n, RATES_2G, sizeof RATES_2G); n += (int)sizeof RATES_2G;
    q.band_data[1].offset = (u16)n; q.band_data[1].len = sizeof RATES_5G; memcpy(b + n, RATES_5G, sizeof RATES_5G); n += (int)sizeof RATES_5G;
    q.common_data.offset = (u16)n;

    // Прошивке с командой версии 15 канал описывают по-старому, полем band.
    iwx_scan_channel_params_v6 p;
    memset(&p, 0, sizeof p);
    p.flags = IWX_SCAN_CHANNEL_FLAG_ENABLE_CHAN_ORDER;
    p.count = 1;
    p.n_aps_override[0] = 10; p.n_aps_override[1] = 2;
    p.channel_config[0].v2.channel_num = (u8)tuned;
    p.channel_config[0].v2.band = band24() ? IWX_PHY_BAND_24 : IWX_PHY_BAND_5;
    p.channel_config[0].v2.iter_count = 1;
    memcpy(&c.scan_params.channel_params, &p, sizeof p);

    scanDone = false;
    if (!command(id(IWX_LONG_GROUP, IWX_SCAN_REQ_UMAC), c)) return false;
    if (waitFor(scanDone, SCAN_MS)) return true;
    if (crashed) return false;
    klog::f("iwx: поиск на канале %d не закончился\n", tuned);
    iwx_umac_scan_abort stop{};
    command(id(IWX_LONG_GROUP, IWX_SCAN_ABORT_UMAC), stop);
    return waitFor(scanDone, SCAN_MS);
}

bool tune(int channel, bool scanning) {
    if (!up || crashed || !leave()) return false;
    tuned = channel;
    if (!allowed(channel)) return false;
    return !scanning || listen();                    // для входа всё включит associate(), она зовётся следом
}

bool joinChannel(const u8 bssid[6]) {
    memset(&target, 0, sizeof target);
    memcpy(target.bssid, bssid, 6);
    target.interval = 100; target.dtimPeriod = 1;
    if (!(have.phy = phyContext(IWX_FW_CTXT_ACTION_ADD)) || !receiveChains()) return false;
    if (!(have.mac = macContext(IWX_FW_CTXT_ACTION_ADD, 0))) return false;
    if (!(have.binding = bind(IWX_FW_CTXT_ACTION_ADD))) return false;
    if (!(have.station = stationEntry(false))) return false;
    if (!(have.queue = openQueue())) return false;
    iwx_statistics_cmd fresh{};
    fresh.flags = IWX_STATISTICS_FLG_CLEAR;
    if (!command(IWX_STATISTICS_CMD, fresh) || !protect(IWX_FW_CTXT_ACTION_ADD)) return false;
    // На части каналов прошивка молчит, пока сама не услышит точку. Заодно узнаём её часы.
    wantBeacon = true;
    const u64 end = nowMs() + HEAR_MS;
    while (wantBeacon && !crashed && nowMs() < end) { pump(); bus.delay(1000); }
    return !crashed;
}

bool joinNetwork(int aid) {
    if (!have.queue || !stationEntry(true) || !macContext(IWX_FW_CTXT_ACTION_MODIFY, aid)) return false;
    iwx_sf_cfg_cmd fifo{};
    fifo.state = IWX_SF_FULL_ON;
    fifo.watermark[0] = IWX_SF_W_MARK_SCAN; fifo.watermark[1] = IWX_SF_W_MARK_LEGACY;
    static constexpr u32 FULL[IWX_SF_NUM_SCENARIO][IWX_SF_NUM_TIMEOUT_TYPES] = {
        { IWX_SF_SINGLE_UNICAST_AGING_TIMER, IWX_SF_SINGLE_UNICAST_IDLE_TIMER }, { IWX_SF_AGG_UNICAST_AGING_TIMER, IWX_SF_AGG_UNICAST_IDLE_TIMER },
        { IWX_SF_MCAST_AGING_TIMER, IWX_SF_MCAST_IDLE_TIMER }, { IWX_SF_BA_AGING_TIMER, IWX_SF_BA_IDLE_TIMER },
        { IWX_SF_TX_RE_AGING_TIMER, IWX_SF_TX_RE_IDLE_TIMER },
    };
    for (int i = 0; i < IWX_SF_NUM_SCENARIO; ++i)
        for (int j = 0; j < IWX_SF_NUM_TIMEOUT_TYPES; ++j) { fifo.long_delay_timeouts[i][j] = IWX_SF_LONG_DELAY_AGING_TIMER; fifo.full_on_timeouts[i][j] = FULL[i][j]; }
    iwx_mcast_filter_cmd groups;
    memset(&groups, 0, sizeof groups);
    groups.filter_own = 1; groups.pass_all = 1;
    memcpy(groups.bssid, target.bssid, 6);
    iwx_device_power_cmd device{};
    iwx_mac_power_cmd awake{};
    awake.keep_alive_seconds = 25;
    iwx_tlc_config_cmd_v4 rates{};
    rates.sta_id = STATION;
    rates.max_ch_width = IWX_TLC_MNG_CH_WIDTH_20MHZ;
    rates.mode = IWX_TLC_MNG_MODE_NON_HT;
    rates.chains = txChains & 1 ? IWX_TLC_MNG_CHAIN_A_MSK : IWX_TLC_MNG_CHAIN_B_MSK;
    rates.non_ht_rates = (u16)rateBits();
    rates.max_mpdu_len = MPDU_MAX;
    tlcRate10 = band24() ? 10 : 60;
    if (!command(IWX_REPLY_SF_CFG_CMD, fifo) || !command(IWX_MCAST_FILTER_CMD, groups) || !command(IWX_POWER_TABLE_CMD, device) ||
        !command(IWX_MAC_PM_POWER_TABLE, awake) || !command(id(IWX_DATA_PATH_GROUP, IWX_TLC_MNG_CONFIG_CMD), rates)) return false;
    associated = true; protectDue = false;
    return true;
}

void associate(const u8 bssid[6], int aid) {
    if (!up || crashed) return;
    if (!(aid ? joinNetwork(aid) : joinChannel(bssid))) klog::f("iwx: точка %s не настроилась\n", aid ? "после входа" : "перед входом");
}

Sent transmit(u8* f, int n, bool data) {
    if (!up || crashed || !have.queue || n < HEADER || n > SLOT - PAYLOAD_AT) return Sent::FAILED;
    const u16 waiting = (u16)(dataHw - tailHw);
    if (waiting >= SLOTS - 1) return Sent::BUSY;
    const bool toStation = data && associated && !(f[4] & 1);
    const int header = (f[0] & 0x8c) == 0x88 ? HEADER + 2 : HEADER, pad = header & 2, body = n - header;
    u8* slot = slots.v + (dataHw % SLOTS) * SLOT;
    const u64 at = slots.p + (u64)(dataHw % SLOTS) * SLOT;
    iwx_cmd_header h{};
    h.code = IWX_TX_CMD; h.idx = (u8)dataHw; h.qid = (u8)dataQueue;
    iwx_tx_cmd_gen3 t;
    memset(&t, 0, sizeof t);
    t.len = (u16)n;
    t.offload_assist = IWX_TX_CMD_OFFLD_MH_SIZE((u32)header / 2) | (pad ? IWX_TX_CMD_OFFLD_PAD : 0);
    t.flags = IWX_TX_FLAGS_ENCRYPT_DIS;
    if (!toStation) {
        // Служебные кадры идут на самой надёжной скорости: 1 Мбит/с или 6 на 5 ГГц, номер скорости 0.
        const u32 antenna = txChains & 1 ? IWX_RATE_MCS_ANT_A_MSK : IWX_RATE_MCS_ANT_B_MSK;
        t.flags |= IWX_TX_FLAGS_CMD_RATE;
        t.rate_n_flags = antenna | (band24() ? IWX_RATE_MCS_CCK_MSK : IWX_RATE_MCS_LEGACY_OFDM_MSK);
    } else if (!(f[1] & 0x40)) t.flags |= IWX_TX_FLAGS_HIGH_PRI;     // обмен ключами
    constexpr int HEAD = sizeof h + sizeof t;
    static_assert(HEAD + HEADER + 4 <= PAYLOAD_AT);
    memcpy(slot, &h, sizeof h);
    memcpy(slot + sizeof h, &t, sizeof t);
    memcpy(slot + HEAD, f, (usize)header);
    memset(slot + HEAD + header, 0, (usize)pad);
    memcpy(slot + PAYLOAD_AT, f + header, (usize)body);
    const u64 p[3] = { at, at + IWX_FIRST_TB_SIZE, at + PAYLOAD_AT };
    const int size[3] = { IWX_FIRST_TB_SIZE, HEAD + header + pad - IWX_FIRST_TB_SIZE, body };
    describe(descriptor(dataRing, dataHw % RING), body ? 3 : 2, p, size);
    byteCount(dataHw % RING) = (u16)n;               // описание кадра помещается в первые 64 байта, больше чипу читать незачем
    asm volatile("" ::: "memory");
    if (!waiting) sentAt = nowMs();
    ++dataHw;
    wr(IWX_HBUS_TARG_WRPTR, (u32)dataQueue << IWX_HBUS_TARG_WRPTR_Q_SHIFT | dataHw);
    ++counters.sent;
    return Sent::OK;
}

void power(bool on) { if (on && (!up || crashed)) { stopChip(); startChip(); } else if (!on && up) stopChip(); }

bool allocate() {
    const auto get = [](Dma& d, int bytes) { return d.v || (d.v = static_cast<u8*>(bus.dma(bytes, d.p))); };
    static_assert(sizeof(iwx_prph_scratch) <= PAGE && sizeof(iwx_context_info_gen3) <= PAGE && sizeof(iwx_tfh_tfd) == 256);
    bool ok = get(context, PAGE) && get(scratch, PAGE) && get(info, PAGE) && get(rxStatus, PAGE) && get(commandBuffer, PAGE) && get(byteCounts, PAGE) &&
              get(freeRing, BUFFERS * (int)sizeof(iwx_rx_transfer_desc)) && get(usedRing, BUFFERS * (int)sizeof(iwx_rx_completion_desc)) &&
              get(commandRing, RING * (int)sizeof(iwx_tfh_tfd)) && get(dataRing, RING * (int)sizeof(iwx_tfh_tfd)) &&
              get(slots, SLOTS * SLOT) && get(loaderCopy, loader.size);
    for (int i = 0; ok && i < BUFFER_PARTS; ++i) ok = get(buffers[i], BUFFERS / BUFFER_PARTS * BUFFER);
    for (int i = 0; ok && i < lmacCount + umacCount + pagingCount; ++i) ok = get(images[i], SECTION_MAX);
    return ok;
}
}

// ---------------- Наружу ----------------
bool attach(const Bus& b, const u8* firmware, int size, u8 out[6]) {
    bus = b;
    up = crashed = associated = false;
    counters = Stats{};
    memset(&have, 0, sizeof have);
    const u32 revision = rd(IWX_CSR_HW_REV);
    if (revision == ALL) return fail("карта не отвечает");
    klog::f("iwx: чип %x, радио %x\n", revision, rd(IWX_CSR_HW_RF_ID));
    if (IWX_CSR_HW_REV_TYPE(revision) != 0x37) return fail("этот чип драйвер не знает");
    // Прошивка подписана под одно радио, на другом она не запустится.
    const u32 kind = IWX_CSR_HW_RFID_TYPE(rd(IWX_CSR_HW_RF_ID));
    if (kind != 0x10a && kind != 0x10c && kind != 0x100) klog::f("iwx: радио незнакомое, пробую как AX201\n");
    if (!parseFirmware(firmware, size)) return fail("файл прошивки испорчен");
    if (!allocate()) return fail("не хватило памяти");
    // Адрес и каналы знает только запущенная прошивка.
    if (!launch()) return false;
    const bool read = readCard();
    halt();
    if (!read) return fail("память карты не читается");
    memcpy(out, mac, 6);
    fault = nullptr;
    return true;
}

bool startChip() {
    if (up) return true;
    if (!channelCount) return false;
    if (!radioAllowed()) return fail("радио выключено переключателем на корпусе");
    if (!launch()) return false;
    if (!configure()) { halt(); return fail("карта не приняла настройки"); }
    fault = nullptr;
    up = true;
    return true;
}

void stopChip() {
    if (!up) return;
    up = false;
    if (crashed) ++counters.restarts;
    halt();
    crashed = false;
}

bool running() { return up; }
bool radioAllowed() { return rd(IWX_CSR_GP_CNTRL) & IWX_CSR_GP_CNTRL_REG_FLAG_HW_RF_KILL_SW; }
Radio radio() {
    Radio r;
    r.transmit = transmit; r.tune = tune; r.associate = associate; r.power = power;
    r.channels = channels; r.channelCount = channelCount;
    r.dwellMs = 5;                                   // tune() уже прослушала канал, осталось раздать кадры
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
    if (have.queue && dataHw != tailHw && now - sentAt > STUCK_MS) { klog::f("iwx: передача стоит %u мс\n", (unsigned)(now - sentAt)); autopsy(0); crashed = true; }
    if (!crashed && protectDue) { protectDue = false; protect(IWX_FW_CTXT_ACTION_ADD); }
    return !crashed;
}

const char* error() { return fault; }
bool has5GHz() { return fiveGHz; }
int channel() { return tuned; }
Stats stats() { Stats s = counters; s.mbps10 = associated ? tlcRate10 : 0; return s; }
}
