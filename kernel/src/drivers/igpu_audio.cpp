// ЫвакОС - звук в HDMI/DP через встроенную графику Intel (см. igpu_audio.hpp).
// Регистры и порядок сверены с i915: intel_audio.c (hsw_audio_codec_enable,
// i915_audio_component_get_power, codec_wake_override) и intel_display_power_well.c.

#include "igpu_audio.hpp"
#include "pci.hpp"
#include "../mem/vmm.hpp"
#include "../cpu/pit.hpp"
#include "../sched/sched.hpp"
#include "../lib/klog.hpp"

namespace yvak::igpu_audio {
namespace {
constexpr u64 MMIO_BYTES = 0x100000;
// Питание: запросы драйвера, по два бита на колодец (запрос нечётный, состояние чётный).
constexpr u32 PWR_WELL_CTL2 = 0x45404, PWR_WELLS = 6;
constexpr u32 AUD_PIN_BUF_CTL = 0x48414, AUD_PIN_BUF_ENABLE = 1u << 31;
constexpr u32 AUD_CHICKENBIT = 0x65F10, AUD_CODEC_WAKE = 1u << 15;
// Звук транскодера: шаг 0x100 на транскодер.
constexpr u32 AUD_CFG = 0x65000, AUD_EDID_DATA = 0x65050, AUD_DIP_ELD_CTRL = 0x650B4, AUD_STRIDE = 0x100;
constexpr u32 AUD_PIN_ELD_CP_VLD = 0x650C0;
constexpr u32 CFG_N_VALUE_INDEX = 1u << 29, CFG_N_PROG = 1u << 28, CFG_PIXEL_MASK = 0xFu << 16;
constexpr u32 ELD_ADDRESS_MASK = 0x1Fu << 5;
// Транскодеры A..D: шаг 0x1000.
constexpr u32 TRANS_HTOTAL = 0x60000, TRANS_VTOTAL = 0x6000C, TRANS_DDI_FUNC_CTL = 0x60400;
constexpr u32 TRANSCONF = 0x70008, PIPE_FRMCOUNT = 0x70040, TRANS_STRIDE = 0x1000;
constexpr u32 TRANSCODERS = 4;
constexpr u32 DDI_ENABLE = 1u << 31, DDI_MODE_SHIFT = 24, DDI_MODE_MASK = 7u << 24;
constexpr u32 MODE_HDMI = 0, MODE_DVI = 1, MODE_DP_SST = 2, MODE_DP_MST = 3;
constexpr u32 MEASURE_MS = 500;

volatile u8* g_mmio = nullptr;
bool g_tried = false;

inline u32 rd(u32 r) { return *reinterpret_cast<volatile u32*>(g_mmio + r); }
inline void wr(u32 r, u32 v) { *reinterpret_cast<volatile u32*>(g_mmio + r) = v; }
inline void rmw(u32 r, u32 clear, u32 set) { wr(r, (rd(r) & ~clear) | set); }

void sleepMs(u32 ms) {
    u64 hz = pit::hz() ? pit::hz() : 100;
    u64 ticks = (ms * hz + 999) / 1000;
    if (!ticks) ticks = 1;
    u64 s = pit::ticks();
    while (pit::ticks() - s < ticks) sched::nap();
}

bool mapGpu() {
    if (g_tried) return g_mmio != nullptr;
    g_tried = true;
    pci::Device devs[8];
    int n = pci::findAll(0x03, 0x00, 0xFF, devs, 8);
    for (int i = 0; i < n; ++i) {
        if (devs[i].vendor != 0x8086 || devs[i].bus != 0) continue;
        u64 bar = pci::bar(devs[i], 0);
        if (!bar) continue;
        g_mmio = static_cast<volatile u8*>(vmm::mapMmio(bar, MMIO_BYTES));
        if (g_mmio) klog::f("igpu: графика Intel %04x, звук в HDMI/DP готовлю\n", devs[i].device);
        return g_mmio != nullptr;
    }
    return false;
}

// Таблица частот HDMI для AUD_CONFIG (i915 hdmi_audio_clock): кГц и номер.
struct Clock { u32 khz, index; };
const Clock HDMI_CLOCKS[] = {
    { 25175, 0 }, { 25200, 1 }, { 27000, 2 }, { 27027, 3 }, { 54000, 4 }, { 54054, 5 }, { 74176, 6 },
    { 74250, 7 }, { 148352, 8 }, { 148500, 9 }, { 296703, 10 }, { 297000, 11 }, { 593407, 12 }, { 594000, 13 },
};

// Частоту точек считаю сам: строки и кадры из таймингов, кадры в секунду по счётчику.
u32 measurePixelKhz(u32 t) {
    u32 htotal = (rd(TRANS_HTOTAL + t * TRANS_STRIDE) >> 16) + 1;
    u32 vtotal = (rd(TRANS_VTOTAL + t * TRANS_STRIDE) >> 16) + 1;
    u32 f0 = rd(PIPE_FRMCOUNT + t * TRANS_STRIDE);
    sleepMs(MEASURE_MS);
    u32 frames = rd(PIPE_FRMCOUNT + t * TRANS_STRIDE) - f0;
    u64 khz = (u64)htotal * vtotal * frames * (1000 / MEASURE_MS) / 1000;
    klog::f("igpu: транскодер %u: %ux%u всего, кадров %u за %u мс, точки ~%u кГц\n",
            t, htotal, vtotal, frames, MEASURE_MS, (u32)khz);
    return (u32)khz;
}

u32 nearestClockIndex(u32 khz) {
    u32 best = HDMI_CLOCKS[0].index, diff = 0xFFFFFFFF;
    for (const Clock& c : HDMI_CLOCKS) {
        u32 d = c.khz > khz ? c.khz - khz : khz - c.khz;
        if (d < diff) { diff = d; best = c.index; }
    }
    return best;
}

// Простой ELD: HDMI, стерео LPCM 32/44.1/48 кГц, 16/20/24 бита. Монитор свой ELD не
// отдаёт (EDID мы не читаем), а кодеку нужно знать, что звук принимают.
void writeEld(u32 t, bool dp) {
    static const u8 ELD_BASE[] = {
        0x10, 0x00, 0x05, 0x00,               // версия 2, база 5 слов
        0x60, 0x10, 0x00, 0x01,               // CEA 861-D, без имени; 1 SAD; FL/FR
        0, 0, 0, 0, 0, 0, 0, 0,               // номер порта
        0, 0, 0, 0,                           // производитель, изделие
        0x09, 0x07, 0x07, 0x00,               // LPCM 2 канала, 32/44.1/48, 16/20/24
    };
    u8 eld[sizeof ELD_BASE];
    for (u32 i = 0; i < sizeof eld; ++i) eld[i] = ELD_BASE[i];
    if (dp) eld[5] |= 1u << 2;                // тип соединения: DisplayPort
    rmw(AUD_PIN_ELD_CP_VLD, 1u << (t * 4), 0);
    rmw(AUD_DIP_ELD_CTRL + t * AUD_STRIDE, ELD_ADDRESS_MASK, 0);
    for (u32 i = 0; i < sizeof eld; i += 4)
        wr(AUD_EDID_DATA + t * AUD_STRIDE, eld[i] | (eld[i + 1] << 8) | (eld[i + 2] << 16) | ((u32)eld[i + 3] << 24));
    rmw(AUD_PIN_ELD_CP_VLD, 0, 1u << (t * 4));
}

void configClock(u32 t, bool dp) {
    u32 cfg = rd(AUD_CFG + t * AUD_STRIDE) & ~(CFG_N_VALUE_INDEX | CFG_N_PROG | CFG_PIXEL_MASK);
    if (dp) cfg |= CFG_N_VALUE_INDEX;
    else cfg |= nearestClockIndex(measurePixelKhz(t)) << 16;
    wr(AUD_CFG + t * AUD_STRIDE, cfg);
}
}

bool prepare() {
    if (!mapGpu()) return false;
    u32 req = 0;
    for (u32 w = 0; w < PWR_WELLS; ++w) req |= 1u << (w * 2 + 1);
    wr(PWR_WELL_CTL2, rd(PWR_WELL_CTL2) | req);
    for (int i = 0; i < 20 && (rd(PWR_WELL_CTL2) & (req >> 1)) != (req >> 1); ++i) sleepMs(1);
    rmw(AUD_PIN_BUF_CTL, 0, AUD_PIN_BUF_ENABLE);
    klog::f("igpu: питание %08x, буфер выводов звука %08x\n", rd(PWR_WELL_CTL2), rd(AUD_PIN_BUF_CTL));
    return true;
}

void codecWake(bool on) {
    if (!g_mmio) return;
    rmw(AUD_CHICKENBIT, AUD_CODEC_WAKE, 0);
    sleepMs(2);
    if (!on) return;
    rmw(AUD_CHICKENBIT, 0, AUD_CODEC_WAKE);
    sleepMs(2);
}

int enableOutputs() {
    if (!g_mmio) return 0;
    int n = 0;
    for (u32 t = 0; t < TRANSCODERS; ++t) {
        u32 ddi = rd(TRANS_DDI_FUNC_CTL + t * TRANS_STRIDE);
        if (!(ddi & DDI_ENABLE) || !(rd(TRANSCONF + t * TRANS_STRIDE) & (1u << 31))) continue;
        u32 mode = (ddi & DDI_MODE_MASK) >> DDI_MODE_SHIFT;
        // Прошивка часто зажигает HDMI как DVI: тогда звуку в сигнале нет места.
        if (mode == MODE_DVI) {
            wr(TRANS_DDI_FUNC_CTL + t * TRANS_STRIDE, (ddi & ~DDI_MODE_MASK) | (MODE_HDMI << DDI_MODE_SHIFT));
            klog::f("igpu: транскодер %u был в режиме DVI, перевёл в HDMI\n", t);
            mode = MODE_HDMI;
        }
        if (mode != MODE_HDMI && mode != MODE_DP_SST && mode != MODE_DP_MST) continue;
        bool dp = mode != MODE_HDMI;
        configClock(t, dp);
        rmw(AUD_PIN_ELD_CP_VLD, 0, 1u << (t * 4 + 2));   // выход звука
        writeEld(t, dp);
        klog::f("igpu: звук включён на транскодере %u (%s), AUD_CFG %08x, ELD/выход %08x\n",
                t, dp ? "DP" : "HDMI", rd(AUD_CFG + t * AUD_STRIDE), rd(AUD_PIN_ELD_CP_VLD));
        ++n;
    }
    if (!n) klog::f("igpu: работающих транскодеров с HDMI/DP нет\n");
    return n;
}
}
