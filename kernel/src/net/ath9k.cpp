// ЫвакОС - Atheros AR9462: стадии 1 и 2 (питание и сброс; заливка таблиц
// начальных значений и включение приёмного тракта).
// Номера регистров и порядок сброса взяты из ath9k (Atheros, лицензия ISC),
// см. kernel/third_party/ath9k/ЛИЦЕНЗИЯ. Код написан заново.

#include "ath9k.hpp"
#include "../drivers/pci.hpp"
#include "../mem/vmm.hpp"
#include "../cpu/pit.hpp"
#include "../lib/klog.hpp"

namespace {
// Таблицы начальных значений как есть из ath9k: это просто пары
// "регистр - значение", свои придумать неоткуда.
using u32 = yvak::u32;
#include "../../third_party/ath9k/ar9331_1p1_mac_postamble.h"
#include "../../third_party/ath9k/ar9462_2p0_initvals.h"
}


namespace yvak::net::ath9k {
namespace {
using yvak::u8;
using yvak::u16;
using yvak::u32;
using yvak::u64;

constexpr u32 AR_CFG = 0x0014, AR_IER = 0x0024;
constexpr u32 AR_RC = 0x4000, AR_WA = 0x4004, AR_SREV = 0x4020;
constexpr u32 AR_INTR_SYNC_CAUSE = 0x4028, AR_INTR_SYNC_ENABLE = 0x402C;
constexpr u32 AR_RTC_RC = 0x7000, AR_RTC_RESET = 0x7040, AR_RTC_STATUS = 0x7044,
              AR_RTC_FORCE_WAKE = 0x704C;

constexpr u32 WA_D3_L1_DISABLE = 1u << 14, WA_ASPM_TIMER_DISABLE = 1u << 17;
constexpr u32 RTC_FORCE_WAKE_EN = 1, RTC_FORCE_WAKE_ON_INT = 2;
constexpr u32 RTC_STATUS_M = 0xF, RTC_STATUS_ON = 2;
constexpr u32 RTC_RC_M = 3, RTC_RC_MAC_WARM = 1, RTC_RC_MAC_COLD = 2;
constexpr u32 RC_HOSTIF = 0x100;
constexpr u32 INTR_SYNC_RADM_CPL_TIMEOUT = 0x1000, INTR_SYNC_LOCAL_TIMEOUT = 0x2000;

constexpr u32 SREV_VERSION = 0xF0, SREV_VERSION_S = 4, SREV_REVISION = 7;
// Версия лежит в старших битах, но сдвигать её надо на TYPE2_S, а не на 18.
constexpr u32 SREV_VERSION2 = 0xFFFC0000u, SREV_TYPE2_S = 12;
constexpr u32 SREV_REVISION2 = 0xF00, SREV_REVISION2_S = 8;
constexpr u32 SREV_VERSION_9462 = 0x280, SREV_VERSION_9565 = 0x2C0, SREV_VERSION_9485 = 0x240;

// У AR9462 окно регистров - 128 КиБ: таблицы PHY доходят до 0x18C08,
// при отображении 64 КиБ запись за границу роняла ядро.
constexpr u32 MMIO_SIZE = 0x20000;

// Регистры приёмного тракта и PHY, нужные на втором шаге.
// Блок SM начинается с 0xA200, блок канала - с 0x9800.
constexpr u32 AR_SM_BASE = 0xA200, AR_CHAN_BASE = 0x9800;
constexpr u32 AR_PHY_MODE = AR_SM_BASE + 0x08;
constexpr u32 AR_PHY_ACTIVE = AR_SM_BASE + 0x0C;
constexpr u32 AR_PHY_RFBUS_REQ = AR_SM_BASE + 0x3C;
constexpr u32 AR_PHY_RFBUS_GRANT = AR_SM_BASE + 0x40;
constexpr u32 PHY_RFBUS_REQ_EN = 1, PHY_RFBUS_GRANT_EN = 1;
constexpr u32 AR_PHY_SYNTH_CONTROL = AR_CHAN_BASE + 0x00;
constexpr u32 AR_PHY_65NM_CH0_SYNTH4 = 0x1608C, AR_PHY_65NM_CH0_SYNTH7 = 0x16098;
constexpr u32 PHY_MODE_DYNAMIC = 4;
// Делитель синтезатора из ath9k: chansel = freq * 0x10000 / 15.
constexpr u32 CHANSEL_DIV = 15;

// 2 ГГц, HT20: четвёртая колонка таблиц из пяти.
constexpr int COL_2G_HT20 = 4;

struct Card {
    bool found = false;
    pci::Device dev;
    volatile u8* mmio = nullptr;
    u32 waVal = 0;
    u32 srev = 0;
    u32 version = 0, revision = 0;
    bool phyOn = false;
    char name[48] = "нет";
    char state[96] = "не искали";
} g;

void setState(const char* s) { int i = 0; for (; s[i] && i < (int)sizeof(g.state) - 1; ++i) g.state[i] = s[i]; g.state[i] = 0; }
void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

int g_outside = 0;

// Регистр вне отображённого окна трогать нельзя: это страничная ошибка и
// паника. Лучше пропустить его и сказать об этом в журнал.
inline bool inWindow(u32 off) {
    if (off < MMIO_SIZE) return true;
    if (++g_outside <= 8) klog::f("ath9k: регистр %x вне окна, пропускаю\n", off);
    return false;
}

inline u32 rd(u32 off) { return inWindow(off) ? *reinterpret_cast<volatile u32*>(g.mmio + off) : 0; }
inline void wr(u32 off, u32 v) { if (inWindow(off)) *reinterpret_cast<volatile u32*>(g.mmio + off) = v; }

void udelay(u32 us) {
    u64 hz = pit::hz() ? pit::hz() : 1000;
    u64 ticks = ((u64)us * hz + 999999) / 1000000;
    if (!ticks) ticks = 1;
    u64 t0 = pit::ticks();
    while (pit::ticks() - t0 < ticks) {}
}

// Ждём, пока в регистре под маской появится нужное значение.
bool waitFor(u32 off, u32 mask, u32 want, int us) {
    for (int i = 0; i < us / 10 + 1; ++i) {
        if ((rd(off) & mask) == want) return true;
        udelay(10);
    }
    return false;
}

// Тёплый сброс MAC. Холодный отличается только лишним битом в RTC_RC.
bool resetMac(bool cold) {
    wr(AR_WA, g.waVal);
    udelay(10);
    wr(AR_RTC_FORCE_WAKE, RTC_FORCE_WAKE_EN | RTC_FORCE_WAKE_ON_INT);

    u32 sync = rd(AR_INTR_SYNC_CAUSE) & (INTR_SYNC_LOCAL_TIMEOUT | INTR_SYNC_RADM_CPL_TIMEOUT);
    if (sync) {
        wr(AR_INTR_SYNC_ENABLE, 0);
        wr(AR_RC, RC_HOSTIF);
    }

    wr(AR_RTC_RC, cold ? (RTC_RC_MAC_WARM | RTC_RC_MAC_COLD) : RTC_RC_MAC_WARM);
    udelay(50);
    wr(AR_RTC_RC, 0);
    if (!waitFor(AR_RTC_RC, RTC_RC_M, 0, 10000)) {
        klog::f("ath9k: MAC завис в сбросе, RTC_RC %08x\n", rd(AR_RTC_RC));
        return false;
    }
    wr(AR_RC, 0);
    return true;
}

// Первый сброс после включения: сначала будим RTC, потом сбрасываем MAC.
bool resetPowerOn() {
    wr(AR_WA, g.waVal);
    udelay(10);
    wr(AR_RTC_FORCE_WAKE, RTC_FORCE_WAKE_EN | RTC_FORCE_WAKE_ON_INT);
    wr(AR_RTC_RESET, 0);
    udelay(2);
    wr(AR_RTC_RESET, 1);
    if (!waitFor(AR_RTC_STATUS, RTC_STATUS_M, RTC_STATUS_ON, 10000)) {
        klog::f("ath9k: RTC не просыпается, статус %08x\n", rd(AR_RTC_STATUS));
        return false;
    }
    return resetMac(false);
}

void readSrev() {
    g.srev = rd(AR_SREV);
    // У AR9300 и новее номер версии лежит в старших битах.
    if (g.srev & 0x00000001u) {
        g.version = (g.srev & SREV_VERSION2) >> SREV_TYPE2_S;
        g.revision = (g.srev & SREV_REVISION2) >> SREV_REVISION2_S;
    } else {
        g.version = (g.srev & SREV_VERSION) >> SREV_VERSION_S;
        g.revision = g.srev & SREV_REVISION;
    }
}
}

bool probe() {
    pci::Device devs[8];
    int n = pci::findAll(0x02, 0x80, 0xFF, devs, 8);
    for (int i = 0; i < n; ++i) {
        if (devs[i].vendor != 0x168C) continue;
        g.found = true;
        g.dev = devs[i];
        const char* model = devs[i].device == 0x0034 ? "Qualcomm Atheros AR9462"
                          : devs[i].device == 0x0036 ? "Qualcomm Atheros AR9565"
                          : devs[i].device == 0x0032 ? "Qualcomm Atheros AR9485"
                          : devs[i].device == 0x0030 ? "Atheros AR9380"
                                                     : "Atheros (семейство AR9300)";
        scopy(g.name, model, sizeof(g.name));
        klog::f("ath9k: найдена %s (168c:%04x) на %d:%d.%d\n", g.name, devs[i].device,
                devs[i].bus, devs[i].slot, devs[i].func);
        setState("найдена; команда 'wifi start' включит её");
        return true;
    }
    return false;
}

template <int N>
void writeIni(const u32 (*tab)[N], int rows, int col) {
    for (int i = 0; i < rows; ++i) {
        wr(tab[i][0], tab[i][col]);
        // Карте нужно время между записями в регистры аналоговой части,
        // иначе часть значений теряется.
        if ((i & 0x0F) == 0) udelay(1);
    }
}

// Частота канала задаётся делителем синтезатора, формула из ath9k
// (ar9003_hw_set_channel): сначала объявляем режим 2 ГГц, потом пишем
// делитель и отдельным разом взводим бит загрузки.
void setChannel2g(int mhz) {
    u32 chanSel = ((u32)mhz * 0x10000u) / CHANSEL_DIV;

    wr(AR_PHY_SYNTH_CONTROL, 1u << 29);          // bMode = 1, диапазон 2 ГГц

    u32 s4 = rd(AR_PHY_65NM_CH0_SYNTH4);
    wr(AR_PHY_65NM_CH0_SYNTH4, s4 | 1u);         // длинный сдвиг, у AR9462 это бит 0

    u32 reg = (chanSel << 2) | (1u << 30);       // fracMode = 1
    wr(AR_PHY_65NM_CH0_SYNTH7, reg);
    wr(AR_PHY_65NM_CH0_SYNTH7, reg | (1u << 31));// загрузить канал
}

bool phyStart(int mhz) {
    // Таблицы заливаются в том же порядке, что и в ath9k: сначала MAC,
    // потом питание чипа, потом цифровая часть, потом радио и усиление.
    writeIni(ar9462_2p0_mac_core, (int)(sizeof(ar9462_2p0_mac_core) / sizeof(ar9462_2p0_mac_core[0])), 1);
    writeIni(ar9331_1p1_mac_postamble, (int)(sizeof(ar9331_1p1_mac_postamble) / sizeof(ar9331_1p1_mac_postamble[0])), COL_2G_HT20);
    writeIni(ar9462_2p0_soc_preamble, (int)(sizeof(ar9462_2p0_soc_preamble) / sizeof(ar9462_2p0_soc_preamble[0])), 1);
    writeIni(ar9462_2p0_baseband_core, (int)(sizeof(ar9462_2p0_baseband_core) / sizeof(ar9462_2p0_baseband_core[0])), 1);
    writeIni(ar9462_2p0_baseband_postamble, (int)(sizeof(ar9462_2p0_baseband_postamble) / sizeof(ar9462_2p0_baseband_postamble[0])), COL_2G_HT20);
    writeIni(ar9462_2p0_radio_core, (int)(sizeof(ar9462_2p0_radio_core) / sizeof(ar9462_2p0_radio_core[0])), 1);
    writeIni(ar9462_2p0_radio_postamble, (int)(sizeof(ar9462_2p0_radio_postamble) / sizeof(ar9462_2p0_radio_postamble[0])), COL_2G_HT20);
    writeIni(ar9462_2p0_soc_postamble, (int)(sizeof(ar9462_2p0_soc_postamble) / sizeof(ar9462_2p0_soc_postamble[0])), COL_2G_HT20);
    writeIni(ar9462_2p0_common_rx_gain, (int)(sizeof(ar9462_2p0_common_rx_gain) / sizeof(ar9462_2p0_common_rx_gain[0])), 1);
    writeIni(ar9462_2p0_modes_low_ob_db_tx_gain, (int)(sizeof(ar9462_2p0_modes_low_ob_db_tx_gain) / sizeof(ar9462_2p0_modes_low_ob_db_tx_gain[0])), COL_2G_HT20);
    udelay(1000);

    // Смена канала делается только когда радиошина отдана нам.
    wr(AR_PHY_RFBUS_REQ, PHY_RFBUS_REQ_EN);
    if (!waitFor(AR_PHY_RFBUS_GRANT, PHY_RFBUS_GRANT_EN, PHY_RFBUS_GRANT_EN, 10000)) {
        klog::f("ath9k: радиошина не отдалась\n");
        return false;
    }
    setChannel2g(mhz);
    udelay(1000);
    wr(AR_PHY_RFBUS_REQ, 0);

    wr(AR_PHY_MODE, PHY_MODE_DYNAMIC);
    wr(AR_PHY_ACTIVE, 1);
    udelay(1000);
    u32 act = rd(AR_PHY_ACTIVE);
    klog::f("ath9k: PHY включён, канал %d МГц, PHY_ACTIVE %08x, режим %08x\n", mhz, act, rd(AR_PHY_MODE));
    return (act & 1) != 0;
}

bool present() { return g.found; }
const char* name() { return g.found ? g.name : "нет"; }
const char* status() { return g.state; }

bool start() {
    if (!g.found) { setState("карты нет"); return false; }
    if (!g.mmio) {
        u64 bar = pci::bar(g.dev, 0);
        if (!bar) { setState("нет BAR0"); return false; }
        pci::enableBusMaster(g.dev);
        g.mmio = static_cast<volatile u8*>(vmm::mapMmio(bar, MMIO_SIZE));
        if (!g.mmio) { setState("не отобразилась память карты"); return false; }
        klog::f("ath9k: BAR0 %p\n", (void*)bar);
    }

    if (rd(AR_SREV) == 0xFFFFFFFFu) { setState("карта не отвечает (регистры читаются как FFFFFFFF)"); return false; }

    // Значение AR_WA читаем один раз: спящая карта его не отдаст.
    g.waVal = rd(AR_WA) | WA_D3_L1_DISABLE | WA_ASPM_TIMER_DISABLE;
    wr(AR_IER, 0);

    if (!resetPowerOn()) { setState("карта не сбросилась"); return false; }

    readSrev();
    const char* fam = g.version == SREV_VERSION_9462 ? "AR9462"
                    : g.version == SREV_VERSION_9565 ? "AR9565"
                    : g.version == SREV_VERSION_9485 ? "AR9485" : "неизвестная";
    klog::f("ath9k: SREV %08x, версия %03x (%s), ревизия %u, CFG %08x\n",
            g.srev, g.version, fam, g.revision, rd(AR_CFG));

    if (g.version != SREV_VERSION_9462) {
        setState("чип не AR9462, дальше пока не умею");
        return false;
    }
    if (!phyStart(2412)) {
        setState("таблицы залиты, но радиоблок не поднялся");
        return false;
    }
    g.phyOn = true;
    setState("радиоблок включён на канале 1 (2412 МГц); приёма пакетов ещё нет");
    return true;
}

void stop() {
    if (!g.mmio) return;
    wr(AR_IER, 0);
    resetMac(true);
    setState("выключена");
}

void info(void (*out)(const char*)) {
    char line[128];
    auto put = [&](const char* a, const char* b) {
        int k = 0;
        for (const char* p = a; *p && k < 120; ++p) line[k++] = *p;
        for (const char* p = b; *p && k < 126; ++p) line[k++] = *p;
        line[k] = 0;
        out(line);
    };
    put("Карта: ", g.name);
    put("Состояние: ", g.state);
    if (!g.srev) return;
    char hx[16];
    auto hex = [&](u32 v) { const char* d = "0123456789abcdef"; for (int i = 0; i < 8; ++i) hx[i] = d[(v >> (28 - i * 4)) & 0xF]; hx[8] = 0; return hx; };
    put("SREV: ", hex(g.srev));
}
}
