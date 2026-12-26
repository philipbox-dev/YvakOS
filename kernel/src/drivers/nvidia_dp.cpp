// ЫвакОС - DisplayPort на картах с GSP (см. nvidia_dp.hpp). Номера команд и раскладки
// параметров сверены с nouveau (nvkm/subdev/gsp/rm/r535 и r570, nvrm/disp.h), расчёт
// водяного знака - с dispnv50/disp.c (nv50_sor_dp_watermark_sst), а тот взят у NVIDIA.
#include "nvidia_dp.hpp"
#include "nvidia_gsp_disp.hpp"
#include "nvidia_gsp_rm.hpp"
#include "../lib/string.h"
#include "../sched/sched.hpp"

namespace yvak::nvidia {
namespace {
using gspq_detail::get32;
using gspq_detail::put32;

constexpr u32 DP_AUXCH_CTRL = 0x731341, DP_CTRL = 0x731343, DP_CONFIG_STREAM = 0x731362, DP_SET_MANUAL = 0x731365;
constexpr u32 AUXCH_SIZE = 48, CTRL_SIZE = 28, STREAM_SIZE = 84, MANUAL_SIZE = 4;
constexpr u32 AUX_MAX = 16;
// Команда AUX: тип (1 - родной AUX, 0 - I2C) бит 3, MOT бит 2, чтение 1, запись 0.
constexpr u32 AUX_NATIVE = 1u << 3, AUX_I2C_MOT = 1u << 2, AUX_READ = 1, AUX_WRITE = 0;
constexpr u32 EDID_I2C = 0x50, DPCD_POWER = 0x600, DPCD_CAPS = 16;
// Биты DP_CTRL.cmd и поля data.
constexpr u32 CMD_SET_LANES = 1u << 0, CMD_SET_BW = 1u << 1, CMD_ENHANCED = 1u << 7, CMD_POST_LT_ADJ = 1u << 10,
              CMD_TRAIN_REPEATER = 1u << 13;
constexpr u32 OR_PROTOCOL_DP_B_ = 9;
constexpr int RETRIES = 3;
constexpr u32 REPLY_ACK = 0, REPLY_DEFER = 2;

bool g_manual = false;

void sleepMs(u32 ms) { sched::nap(ms); }

// Один обмен AUX до 16 байт. false - GSP или монитор отказали.
bool aux(const Info& card, u32 displayId, u32 cmd, u32 addr, u8* data, u32 n, FwsecLog log) {
    for (int attempt = 0; attempt < RETRIES; ++attempt) {
        u8 p[AUXCH_SIZE] = {};
        put32(p + 4, displayId);
        p[8] = n == 0;                    // только адрес (конец транзакции I2C)
        put32(p + 12, n ? cmd : (cmd & ~3u) | AUX_WRITE);
        put32(p + 16, addr);
        if (n && !(cmd & AUX_READ)) memcpy(p + 20, data, n);
        put32(p + 36, n ? n - 1 : 0);
        u32 status = 0;
        if (gspRmControl(card, RM_CLIENT, RM_DISP, DP_AUXCH_CTRL, p, sizeof p, status, log)) return false;
        u32 reply = get32(p + 40), retry = get32(p + 44);
        if (status && retry) { sleepMs(retry); continue; }
        if (status) return false;
        // Ответ монитора: 0 ACK, 1 NACK, 2 DEFER (занят, просит повторить).
        if (reply == REPLY_DEFER) { sleepMs(1); continue; }
        if (reply != REPLY_ACK) return false;
        if (n && (cmd & AUX_READ)) memcpy(data, p + 20, n);
        return true;
    }
    return false;
}

bool readDpcd(const Info& card, u32 displayId, u32 addr, u8* out, u32 n, FwsecLog log) {
    for (u32 done = 0; done < n;) {
        u32 k = n - done < AUX_MAX ? n - done : AUX_MAX;
        if (!aux(card, displayId, AUX_NATIVE | AUX_READ, addr + done, out + done, k, log)) return false;
        done += k;
    }
    return true;
}

// GSP по умолчанию сам решает, когда обучать DP. nouveau первым делом забирает это себе,
// иначе DP_CTRL от клиента не слушается.
void setManual(const Info& card, FwsecLog log) {
    if (g_manual) return;
    u8 p[MANUAL_SIZE] = {};
    u32 status = 0;
    if (!gspRmControl(card, RM_CLIENT, RM_DISP, DP_SET_MANUAL, p, sizeof p, status, log))
        gspLogValue(log, "DP вручную, ответ", status);
    g_manual = true;
}

u32 rateKhz(u32 bw) { return bw * 27000; }

bool tryTrain(const Info& card, u32 displayId, const u8* dpcd, u32 lanes, u32 bw, FwsecLog log) {
    u32 cmd = CMD_SET_LANES | CMD_SET_BW | CMD_TRAIN_REPEATER;
    if (dpcd[2] & 0x80) cmd |= CMD_ENHANCED;
    if ((dpcd[2] & 0x20) && !(dpcd[3] & 0x80)) cmd |= CMD_POST_LT_ADJ;
    u32 data = lanes | (bw << 8);
    for (int attempt = 0; attempt < RETRIES; ++attempt) {
        u8 p[CTRL_SIZE] = {};
        put32(p + 4, displayId);
        put32(p + 8, cmd);
        put32(p + 12, data);
        u32 status = 0;
        if (gspRmControl(card, RM_CLIENT, RM_DISP, DP_CTRL, p, sizeof p, status, log)) return false;
        u32 err = get32(p + 16), retry = get32(p + 20);
        gspLogValue(log, "DP обучение: линий", lanes);
        gspLogValue(log, "DP обучение: скорость", bw);
        gspLogValue(log, "DP обучение: ответ", status);
        gspLogValue(log, "DP обучение: ошибка", err);
        if (status && retry) { sleepMs(retry); continue; }
        return !status && !err;
    }
    return false;
}

struct Symbols { u32 waterMark = 0, hBlank = 0, vBlank = 0; bool ok = false; };

// Перенос nv50_sor_dp_watermark_sst: 24 бита на точку, без DSC, TU 64.
Symbols streamSymbols(const DisplayTiming& t, const DpLink& link) {
    constexpr u64 PRECISION = 100000, TU = 64, DEPTH = 24, WM_ADJUST = 2, WM_MIN = 20;
    Symbols s;
    u64 pclk = t.hz, minRate = (u64)rateKhz(link.bw) * 1000, lanes = link.lanes;
    u64 surface = t.width, raster = (u64)t.width + t.hBlank;
    if (!pclk || !lanes || pclk * DEPTH >= 8 * minRate * lanes) return s;
    u64 ratio = pclk * DEPTH * PRECISION / (8 * minRate * lanes);
    if (ratio >= PRECISION) return s;
    u64 wmF = ratio * TU * (PRECISION - ratio) / PRECISION;
    u64 wm = WM_ADJUST + (2 * (DEPTH * PRECISION / (8 * lanes)) + wmF) / PRECISION;
    u64 perLine = surface * DEPTH / (8 * lanes);
    if (wm > 39 || wm > perLine) return s;
    if (wm < WM_MIN) wm = WM_MIN;
    u64 bits = 3 * 8 * lanes + (link.enhancedFraming ? 3 * 8 * lanes : 0) + 3 * 8 * 4;
    u64 rem = surface % lanes;
    bits += rem ? (lanes - rem) * DEPTH : 0;
    u64 clocks = bits * PRECISION / (8 * lanes);
    u64 minHBlank = clocks * pclk / minRate / PRECISION + 12;
    if (minHBlank > raster - surface || surface <= 60) return s;
    i64 h = (i64)((raster - surface - minHBlank) * minRate / pclk) - 1 - 3 - (lanes == 1 ? 9 : lanes == 2 ? 6 : 3);
    i64 v = surface < 40 ? 0 : (i64)((surface - 40) * minRate / pclk) - 1 - (lanes == 1 ? 39 : lanes == 2 ? 21 : 12);
    s.waterMark = (u32)wm;
    s.hBlank = h < 0 ? 0 : (u32)h;
    s.vBlank = v < 0 ? 0 : (u32)v;
    s.ok = true;
    return s;
}
}

void dpReadEdid(const Info& card, GspOutput& o, FwsecLog log) {
    static u8 edid[256];
    u8 zero = 0;
    // Смещение 0 в EEPROM, дальше чтение по 16 байт с MOT, в конце транзакция без данных.
    if (!aux(card, o.displayId, AUX_I2C_MOT | AUX_WRITE, EDID_I2C, &zero, 1, log)) {
        gspLogValue(log, "DP EDID: монитор не ответил по AUX", o.displayId);
        return;
    }
    u32 got = 0;
    for (; got < 128; got += AUX_MAX)
        if (!aux(card, o.displayId, AUX_I2C_MOT | AUX_READ, EDID_I2C, edid + got, AUX_MAX, log)) break;
    aux(card, o.displayId, AUX_READ, EDID_I2C, nullptr, 0, log);
    gspLogValue(log, "DP EDID: прочитано байт", got);
    if (got < 128) return;
    EdidInfo e = parseEdid(edid, got, o.maxHz ? o.maxHz : MAX_TMDS_HZ);
    if (!e.valid) { gspLogValue(log, "DP EDID: не разобрался", 0); return; }
    o.edidRead = true;
    o.width = e.width; o.height = e.height;
    o.widthMm = e.widthMm; o.heightMm = e.heightMm;
    o.timing = e.timing;
    memcpy(o.name, e.name, sizeof o.name);
}

u32 dpWake(const Info& card, u32 displayId, FwsecLog log) {
    constexpr int WAKE_TRIES = 10;
    constexpr u32 WAKE_GAP_MS = 10, AFTER_D0_MS = 20;
    u8 dpcd[DPCD_CAPS] = {};
    int tries = 0;
    bool ok = false;
    // Как drm_dp_dpcd_probe у Linux: спящий приёмник может промолчать на первые запросы.
    while (!ok && tries < WAKE_TRIES) {
        ok = readDpcd(card, displayId, 0, dpcd, sizeof dpcd, log);
        ++tries;
        if (!ok) sleepMs(WAKE_GAP_MS);
    }
    gspLogValue(log, "DP DPCD, попыток", (u64)tries);
    if (!ok) return 0;
    u8 d0 = 1;
    bool woke = aux(card, displayId, AUX_NATIVE | AUX_WRITE, DPCD_POWER, &d0, 1, log);
    gspLogValue(log, woke ? "DP монитор разбужен (D0)" : "DP D0 не принят", displayId);
    sleepMs(AFTER_D0_MS);
    u32 lanes = dpcd[2] & 0x1F, bw = dpcd[1];
    if (lanes != 1 && lanes != 2 && lanes != 4) lanes = 4;
    if (bw > 0x1E) bw = 0x1E;
    gspLogValue(log, "DP DPCD версия", dpcd[0]);
    gspLogValue(log, "DP линий", lanes);
    gspLogValue(log, "DP скорость", bw);
    return dpMaxPixelHz(lanes, bw);
}

const char* dpTrain(const Info& card, u32 displayId, const DisplayTiming& timing, DpLink& link, FwsecLog log) {
    setManual(card, log);
    u8 dpcd[DPCD_CAPS] = {};
    if (!readDpcd(card, displayId, 0, dpcd, sizeof dpcd, log)) return "DPCD монитора не читается";
    gspLogValue(log, "DPCD версия", dpcd[0]);
    gspLogValue(log, "DPCD скорость", dpcd[1]);
    gspLogValue(log, "DPCD линий", dpcd[2] & 0x1F);
    // Монитор мог спать: D0 (nouveau делает так же).
    u8 d0 = 1;
    aux(card, displayId, AUX_NATIVE | AUX_WRITE, DPCD_POWER, &d0, 1, log);
    u32 maxLanes = dpcd[2] & 0x1F, maxBw = dpcd[1];
    if (maxLanes != 1 && maxLanes != 2 && maxLanes != 4) maxLanes = 4;
    if (maxBw > 0x1E) maxBw = 0x1E;
    static const u32 RATES[] = { 0x06, 0x0A, 0x14, 0x1E };
    u64 needKhz = (u64)timing.hz / 1000 * 24 / 8;
    // Как nouveau: больше линий, меньше скорость. Сначала то, чего хватает режиму.
    for (u32 lanes = maxLanes; lanes; lanes >>= 1) {
        for (u32 bw : RATES) {
            if (bw > maxBw || (u64)rateKhz(bw) * lanes < needKhz) continue;
            if (tryTrain(card, displayId, dpcd, lanes, bw, log)) {
                link.lanes = lanes; link.bw = bw;
                link.enhancedFraming = (dpcd[2] & 0x80) != 0;
                return nullptr;
            }
        }
    }
    return "DP не обучился ни на одной скорости";
}

const char* dpConfigStream(const Info& card, u32 head, u32 sor, u32 protocol, const DisplayTiming& timing,
                           const DpLink& link, FwsecLog log) {
    Symbols s = streamSymbols(timing, link);
    if (!s.ok) return "режим не влезает в линию DP";
    gspLogValue(log, "DP водяной знак", s.waterMark);
    gspLogValue(log, "DP символов hblank", s.hBlank);
    gspLogValue(log, "DP символов vblank", s.vBlank);
    u8 p[STREAM_SIZE] = {};
    put32(p + 4, head);
    put32(p + 8, sor);
    put32(p + 12, protocol == OR_PROTOCOL_DP_B_ ? 1 : 0);
    p[16] = 1;                            // bEnableOverride
    put32(p + 24, s.hBlank);
    put32(p + 28, s.vBlank);
    p[68] = link.enhancedFraming ? 1 : 0;
    put32(p + 72, 64);                    // tuSize
    put32(p + 76, s.waterMark);
    u32 status = 0;
    if (const char* e = gspRmControl(card, RM_CLIENT, RM_DISP, DP_CONFIG_STREAM, p, sizeof p, status, log)) return e;
    gspLogValue(log, "DP поток, ответ", status);
    return status ? "GSP не принял поток DP" : nullptr;
}
// Сон монитора: D3 в DPCD 0x600. Перед сном запоминаю линию (0x100 скорость, 0x101 линии),
// после пробуждения смотрю статус линий и, если монитор её потерял, обучаю заново на тех же
// параметрах, как nouveau при возврате из DPMS.
namespace {
constexpr u32 DPCD_LINK_BW = 0x100, DPCD_LANE_STATUS = 0x202;
constexpr u8 POWER_D0 = 1, POWER_D3 = 2;
constexpr u8 LANE_OK = 0x7;   // CR_DONE, EQ_DONE, SYMBOL_LOCKED
struct Slept { u32 displayId; u8 bw, lanes; };
Slept g_slept[GSP_MAX_OUTPUTS];
int g_nslept = 0;

bool linkOk(const Info& card, u32 displayId, u32 lanes, FwsecLog log) {
    u8 st[3] = {};
    if (!readDpcd(card, displayId, DPCD_LANE_STATUS, st, sizeof st, log)) return false;
    for (u32 l = 0; l < lanes && l < 4; ++l)
        if (((st[l / 2] >> ((l & 1) * 4)) & LANE_OK) != LANE_OK) return false;
    return lanes < 2 || (st[2] & 1);
}
}

int dpSleep(const Info& card, const u32* ids, int n, FwsecLog log) {
    g_nslept = 0;
    for (int i = 0; i < n && g_nslept < GSP_MAX_OUTPUTS; ++i) {
        u8 cfg[2] = {};
        if (!readDpcd(card, ids[i], DPCD_LINK_BW, cfg, sizeof cfg, log)) continue;
        u8 d3 = POWER_D3;
        if (!aux(card, ids[i], AUX_NATIVE | AUX_WRITE, DPCD_POWER, &d3, 1, log)) continue;
        g_slept[g_nslept++] = Slept{ ids[i], cfg[0], (u8)(cfg[1] & 0x1F) };
        gspLogValue(log, "DP монитор уснул (D3)", ids[i]);
    }
    return g_nslept;
}

int dpWakeSlept(const Info& card, FwsecLog log) {
    constexpr int WAKE_TRIES = 10;
    constexpr u32 WAKE_GAP_MS = 10, SETTLE_MS = 60;
    int woke = 0;
    for (int i = 0; i < g_nslept; ++i) {
        const Slept& s = g_slept[i];
        u8 d0 = POWER_D0;
        bool ok = false;
        for (int t = 0; t < WAKE_TRIES && !ok; ++t) {
            ok = aux(card, s.displayId, AUX_NATIVE | AUX_WRITE, DPCD_POWER, &d0, 1, log);
            if (!ok) sleepMs(WAKE_GAP_MS);
        }
        if (!ok) { gspLogValue(log, "DP монитор не проснулся", s.displayId); continue; }
        sleepMs(SETTLE_MS);
        u32 lanes = s.lanes == 1 || s.lanes == 2 || s.lanes == 4 ? s.lanes : 4;
        if (!linkOk(card, s.displayId, lanes, log)) {
            u8 dpcd[DPCD_CAPS] = {};
            readDpcd(card, s.displayId, 0, dpcd, sizeof dpcd, log);
            setManual(card, log);
            bool trained = s.bw && tryTrain(card, s.displayId, dpcd, lanes, s.bw, log);
            gspLogValue(log, trained ? "DP линия обучена заново" : "DP линию обучить не вышло", s.displayId);
        }
        ++woke;
    }
    g_nslept = 0;
    return woke;
}

// Яркость по DDC/CI: I2C поверх AUX, адрес 0x37, команда Set VCP 0x10 (яркость).
bool dpDdcBrightness(const Info& card, u32 displayId, int percent, FwsecLog log) {
    constexpr u32 DDC_CI = 0x37;
    constexpr u8 HOST = 0x51, LEN_SET = 0x84, OP_SET_VCP = 0x03, VCP_BRIGHTNESS = 0x10, DEST = 0x6E;
    u8 v = (u8)(percent < 0 ? 0 : percent > 100 ? 100 : percent);
    u8 m[7] = { HOST, LEN_SET, OP_SET_VCP, VCP_BRIGHTNESS, 0, v, 0 };
    u8 chk = DEST;
    for (int i = 0; i < 6; ++i) chk ^= m[i];
    m[6] = chk;
    bool ok = aux(card, displayId, AUX_I2C_MOT | AUX_WRITE, DDC_CI, m, sizeof m, log);
    aux(card, displayId, AUX_WRITE, DDC_CI, nullptr, 0, log);
    return ok;
}
}
