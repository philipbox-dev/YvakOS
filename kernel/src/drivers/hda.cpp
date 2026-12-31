// ЫвакОС - драйвер Intel High Definition Audio.

#include "jack.hpp"
#include "hda.hpp"
#include "hdainput.hpp"
#include "pci.hpp"
#include "igpu_audio.hpp"
#include "../audio/audio.hpp"
#include "../mem/pmm.hpp"
#include "../mem/vmm.hpp"
#include "../cpu/pit.hpp"
#include "../sched/sched.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"

namespace yvak::hda {
using namespace yvak;

namespace {
constexpr u32 REG_GCAP      = 0x00;
constexpr u32 REG_GCTL      = 0x08;
constexpr u32 REG_STATESTS  = 0x0E;
constexpr u32 REG_INTCTL    = 0x20;
constexpr u32 REG_CORBLBASE = 0x40;
constexpr u32 REG_CORBUBASE = 0x44;
constexpr u32 REG_CORBWP    = 0x48;
constexpr u32 REG_CORBRP    = 0x4A;
constexpr u32 REG_CORBCTL   = 0x4C;
constexpr u32 REG_CORBSIZE  = 0x4E;
constexpr u32 REG_RIRBLBASE = 0x50;
constexpr u32 REG_RIRBUBASE = 0x54;
constexpr u32 REG_RIRBWP    = 0x58;
constexpr u32 REG_RINTCNT   = 0x5A;
constexpr u32 REG_RIRBCTL   = 0x5C;
constexpr u32 REG_RIRBSTS   = 0x5D;
constexpr u32 REG_RIRBSIZE  = 0x5E;

constexpr u32 SD_BASE = 0x80, SD_STRIDE = 0x20;
constexpr u32 SD_CTL = 0x00, SD_STS = 0x03, SD_LPIB = 0x04, SD_CBL = 0x08;
constexpr u32 SD_LVI = 0x0C, SD_FMT = 0x12, SD_BDPL = 0x18, SD_BDPU = 0x1C;

constexpr u32 VERB_GET_PARAM      = 0xF0000;
constexpr u32 VERB_GET_CONN_ENTRY = 0xF0200;
constexpr u32 VERB_SET_CONN_SEL   = 0x70100;
constexpr u32 VERB_SET_FORMAT     = 0x20000;
constexpr u32 VERB_SET_AMP        = 0x30000;
constexpr u32 VERB_SET_STREAM     = 0x70600;
constexpr u32 VERB_SET_PIN_CTL    = 0x70700;
constexpr u32 VERB_SET_POWER      = 0x70500;
constexpr u32 VERB_SET_EAPD       = 0x70C00;
constexpr u32 VERB_GET_CFG_DEF    = 0xF1C00;

constexpr u32 PARAM_VENDOR    = 0x00;
constexpr u32 PARAM_SUBNODES  = 0x04;
constexpr u32 PARAM_FG_TYPE   = 0x05;
constexpr u32 PARAM_WIDGET_CAP= 0x09;
constexpr u32 PARAM_PIN_CAP   = 0x0C;
constexpr u32 PARAM_AMP_IN    = 0x0D;
constexpr u32 PARAM_AMP_OUT   = 0x12;
constexpr u32 PARAM_CONN_LEN  = 0x0E;

constexpr int WT_DAC = 0, WT_ADC = 1, WT_MIXER = 2, WT_SELECTOR = 3, WT_PIN = 4;

constexpr u32 BDL_ENTRIES = 4;
constexpr u32 CHUNK_BYTES = 8192;
constexpr u32 RING_BYTES  = BDL_ENTRIES * CHUNK_BYTES;
constexpr u32 BYTES_PER_FRAME = audio::CHANNELS * 2;

struct __attribute__((packed)) BdlEntry { u64 addr; u32 len; u32 flags; };

volatile u8* g_mmio = nullptr;
pci::Device  g_dev;
bool  g_ready = false;
const char* g_name = "нет";

u32* g_corb = nullptr; u64 g_corbPhys = 0;
u64* g_rirb = nullptr; u64 g_rirbPhys = 0;
u16  g_corbWp = 0, g_rirbRp = 0;
int  g_corbEntries = 256, g_rirbEntries = 256;

u8*  g_ring = nullptr; u64 g_ringPhys = 0;
BdlEntry* g_bdl = nullptr; u64 g_bdlPhys = 0;
u32  g_outStream = 0;
u32  g_writePos = 0;
u32  g_fills = 0;
// Запас впереди того, что играет карта: это и есть задержка вывода. Поток подкачки
// просыпается раз в миллисекунду, 10 мс хватает с запасом; при недоливе запас растёт сам.
constexpr u32 LATENCY_MIN_MS = 4, LATENCY_MAX_MS = 80, LATENCY_STEP_MS = 5;
constexpr u32 SILENCE_GUARD_MS = 20;    // тишина за головой записи на случай опоздания
u32  g_latencyMs = 10, g_wantLatencyMs = 10;
u32  g_underruns = 0;
inline u32 msToBytes(u32 ms) { return ms * audio::RATE / 1000 * BYTES_PER_FRAME; }

int  g_codec = -1, g_dac = -1, g_pin = -1;
// Остальные выходы (наушники, линейный): у каждого свой ЦАП или общий с главным.
constexpr int MAX_XDAC = 4;
int  g_xdac[MAX_XDAC]; int g_nxdac = 0;

// Запись: АЦП, входной пин и свой поток DMA (входные потоки идут первыми, индекс 0).
// Кольцо карты маленькое (170 мс), поэтому pump() перекладывает его в программный
// буфер на две секунды, откуда читает audio::captureRead.
int  g_adc = -1, g_inPin = -1, g_inKind = 0;   // 1 микрофон в гнезде, 2 встроенный, 3 линейный
u8*  g_inRing = nullptr; u64 g_inRingPhys = 0;
BdlEntry* g_inBdl = nullptr; u64 g_inBdlPhys = 0;
bool g_capOn = false;
u32  g_inReadPos = 0;
constexpr u32 CAP_FIFO_BYTES = 2 * audio::RATE * BYTES_PER_FRAME;
u8*  g_capFifo = nullptr;
volatile u32 g_capHead = 0, g_capTail = 0;   // в байтах, по модулю CAP_FIFO_BYTES
volatile u32 g_capPeak = 0;
u32  g_capOverruns = 0;
u32  g_vendor = 0;

inline u8  r8 (u32 o) { return *reinterpret_cast<volatile u8*> (g_mmio + o); }
inline u16 r16(u32 o) { return *reinterpret_cast<volatile u16*>(g_mmio + o); }
inline u32 r32(u32 o) { return *reinterpret_cast<volatile u32*>(g_mmio + o); }
inline void w8 (u32 o, u8 v)  { *reinterpret_cast<volatile u8*> (g_mmio + o) = v; }
inline void w16(u32 o, u16 v) { *reinterpret_cast<volatile u16*>(g_mmio + o) = v; }
inline void w32(u32 o, u32 v) { *reinterpret_cast<volatile u32*>(g_mmio + o) = v; }

inline u32 sdReg(u32 off) { return SD_BASE + g_outStream * SD_STRIDE + off; }

void msleep(u64 ms) {
    u64 hz = pit::hz() ? pit::hz() : 100;
    u64 ticks = (ms * hz + 999) / 1000; if (!ticks) ticks = 1;
    u64 s = pit::ticks();
    while (pit::ticks() - s < ticks) sched::nap();
}

void flushRange(const void* p, u32 len) {
    u64 a = (u64)p & ~63ull, end = (u64)p + len;
    for (; a < end; a += 64) asm volatile("clflush (%0)" :: "r"(a) : "memory");
    asm volatile("mfence" ::: "memory");
}

void spin(u32 n) { u32 total = n * 1000; for (u32 i = 0; i < total; ++i) asm volatile("pause"); }

bool codecCmd(int codec, int nid, u32 verb, u32 payload, u32* out) {
    if (!g_corb || !g_rirb) return false;
    u32 val = ((u32)codec << 28) | ((u32)nid << 20) | verb | (payload & 0xFF);

    if (verb == VERB_SET_FORMAT || verb == VERB_SET_AMP)
        val = ((u32)codec << 28) | ((u32)nid << 20) | verb | (payload & 0xFFFF);

    u16 wp = (u16)((g_corbWp + 1) % g_corbEntries);
    g_corb[wp] = val;
    g_corbWp = wp;
    w16(REG_CORBWP, wp);

    u64 hz = pit::hz() ? pit::hz() : 100;
    u64 deadline = pit::ticks() + (hz / 20 + 2);
    for (;;) {
        u16 rwp = (u16)(r16(REG_RIRBWP) & 0xFF);
        if (rwp != g_rirbRp) {
            g_rirbRp = (u16)((g_rirbRp + 1) % g_rirbEntries);
            u64 resp = g_rirb[g_rirbRp];

            w8(REG_RIRBSTS, 0x05);
            if (out) *out = (u32)resp;
            return true;
        }
        if (pit::ticks() > deadline) return false;
        asm volatile("pause");
    }
}

u32 getParam(int nid, u32 param) {
    u32 v = 0;
    return codecCmd(g_codec, nid, VERB_GET_PARAM, param, &v) ? v : 0;
}

bool setupRings() {
    if (!g_corb) {
        u64 phys = pmm::allocContiguous(2);
        if (!phys) return false;
        g_corbPhys = phys;
        g_rirbPhys = phys + 4096;
        g_corb = static_cast<u32*>(pmm::phys2virt(g_corbPhys));
        g_rirb = static_cast<u64*>(pmm::phys2virt(g_rirbPhys));
    }
    memset(g_corb, 0, 4096);
    memset(g_rirb, 0, 4096);

    w8(REG_CORBCTL, 0);
    w8(REG_RIRBCTL, 0);

    u8 csz = r8(REG_CORBSIZE);
    if (csz & 0x40) { w8(REG_CORBSIZE, (u8)((csz & 0xF0) | 0x2)); g_corbEntries = 256; }
    else            { w8(REG_CORBSIZE, (u8)((csz & 0xF0) | 0x1)); g_corbEntries = 16;  }
    u8 rsz = r8(REG_RIRBSIZE);
    if (rsz & 0x40) { w8(REG_RIRBSIZE, (u8)((rsz & 0xF0) | 0x2)); g_rirbEntries = 256; }
    else            { w8(REG_RIRBSIZE, (u8)((rsz & 0xF0) | 0x1)); g_rirbEntries = 16;  }

    w32(REG_CORBLBASE, (u32)(g_corbPhys & 0xFFFFFFFF));
    w32(REG_CORBUBASE, (u32)(g_corbPhys >> 32));
    w32(REG_RIRBLBASE, (u32)(g_rirbPhys & 0xFFFFFFFF));
    w32(REG_RIRBUBASE, (u32)(g_rirbPhys >> 32));

    w16(REG_CORBRP, 0x8000);
    for (int i = 0; i < 1000 && !(r16(REG_CORBRP) & 0x8000); ++i) spin(1);
    w16(REG_CORBRP, 0);
    for (int i = 0; i < 1000 && (r16(REG_CORBRP) & 0x8000); ++i) spin(1);

    w16(REG_CORBWP, 0);
    g_corbWp = 0;
    w16(REG_RIRBWP, 0x8000);
    g_rirbRp = 0;
    w16(REG_RINTCNT, 0xFF);

    w8(REG_RIRBSTS, 0x05);
    w8(REG_CORBCTL, 0x02);
    w8(REG_RIRBCTL, 0x02);
    return true;
}

struct Widget { u8 nid; u8 type; u8 connCount; u8 sel; u32 caps; u8 conn[16]; };
Widget g_wid[128]; int g_nwid = 0;

Widget* findWidget(int nid) {
    for (int i = 0; i < g_nwid; ++i) if (g_wid[i].nid == nid) return &g_wid[i];
    return nullptr;
}

void readConnections(Widget& w) {
    w.connCount = 0;
    u32 len = getParam(w.nid, PARAM_CONN_LEN);
    bool longForm = (len & 0x80) != 0;
    int n = (int)(len & 0x7F);
    if (n > 16) n = 16;
    for (int i = 0; i < n; ) {
        u32 v = 0;
        if (!codecCmd(g_codec, w.nid, VERB_GET_CONN_ENTRY, (u32)(longForm ? i * 2 : i * 4), &v)) return;
        const int per = longForm ? 2 : 4, bits = longForm ? 16 : 8;
        for (int k = 0; k < per && i < n; ++k, ++i) {
            const u32 e = v >> (bits * k);
            const u8 nid = (u8)(e & 0x7F);
            // Старший бит - диапазон: все узлы от прошлого до этого.
            if ((e >> (bits - 1) & 1) && w.connCount)
                for (int x = w.conn[w.connCount - 1] + 1; x < nid && w.connCount < 16; ++x) w.conn[w.connCount++] = (u8)x;
            if (w.connCount < 16) w.conn[w.connCount++] = nid;
        }
    }
}

void enumerateWidgets(int afg) {
    g_nwid = 0;
    u32 sub = getParam(afg, PARAM_SUBNODES);
    int start = (int)((sub >> 16) & 0xFF), count = (int)(sub & 0xFF);
    for (int i = 0; i < count && g_nwid < 128; ++i) {
        int nid = start + i;
        u32 cap = getParam(nid, PARAM_WIDGET_CAP);
        Widget& w = g_wid[g_nwid++];
        w.nid = (u8)nid;
        w.type = (u8)((cap >> 20) & 0xF);
        w.caps = cap;
        w.sel = 0;
        readConnections(w);
    }
}

bool findDac(int nid, int depth, u8* path, int& plen) {
    if (depth > 5) return false;
    Widget* w = findWidget(nid);
    if (!w) return false;
    if (w->type == WT_DAC) { path[plen++] = (u8)nid; return true; }
    if (w->type != WT_PIN && w->type != WT_MIXER && w->type != WT_SELECTOR) return false;
    for (int i = 0; i < w->connCount; ++i) {
        int save = plen;
        path[plen++] = (u8)nid;
        if (findDac(w->conn[i], depth + 1, path, plen)) {
            w->sel = (u8)i;
            if (w->type == WT_SELECTOR || w->type == WT_MIXER)
                codecCmd(g_codec, nid, VERB_SET_CONN_SEL, (u32)i, nullptr);
            return true;
        }
        plen = save;
    }
    return false;
}

int pinScore(int nid) {
    u32 cap = getParam(nid, PARAM_PIN_CAP);
    if (!(cap & 0x10)) return 0;
    u32 cfg = 0;
    codecCmd(g_codec, nid, VERB_GET_CFG_DEF, 0, &cfg);
    u32 conn = (cfg >> 30) & 0x3;
    if (conn == 1) return 0;
    u32 dev = (cfg >> 20) & 0xF;
    if (dev == 1) return 3;
    if (dev == 0) return 2;
    if (dev == 2) return 1;
    return 0;
}

int g_afg = -1;

u32 ampCaps(const Widget* w, u32 param) {
    if (w && (w->caps & (1u << 3))) return getParam(w->nid, param);
    return g_afg >= 0 ? getParam(g_afg, param) : 0;
}

u32 zeroDb(u32 caps) {
    u32 steps = (caps >> 8) & 0x7F, offset = caps & 0x7F;
    if (offset > steps) offset = steps;
    return offset;
}

void unmute(int nid) {
    Widget* w = findWidget(nid);

    if (!w || (w->caps & (1u << 2)))
        codecCmd(g_codec, nid, VERB_SET_AMP, 0xB000 | zeroDb(ampCaps(w, PARAM_AMP_OUT)), nullptr);
    if (!w || !(w->caps & (1u << 1))) return;

    u32 in = ampCaps(w, PARAM_AMP_IN);
    int n = w->type == WT_MIXER ? w->connCount : 1;
    for (int i = 0; i < n; ++i) {
        bool on = w->type != WT_MIXER || i == w->sel;
        u32 idx = (w->type == WT_SELECTOR || w->type == WT_ADC) ? w->sel : (u32)i;
        u32 v = 0x7000 | (idx << 8) | (on ? zeroDb(in) : 0x80);
        codecCmd(g_codec, nid, VERB_SET_AMP, v, nullptr);
    }
}

int inPinKind(int nid) {
    u32 cap = getParam(nid, PARAM_PIN_CAP);
    if (!(cap & 0x20)) return 0;                 // не умеет быть входом
    u32 cfg = 0;
    codecCmd(g_codec, nid, VERB_GET_CFG_DEF, 0, &cfg);
    u32 conn = (cfg >> 30) & 0x3, dev = (cfg >> 20) & 0xF;
    if (conn == 1) return 0;                     // гнезда нет
    if (dev == 0xA) return conn == 2 ? input::BUILTIN : input::JACK;
    if (dev == 0x8) return input::LINE;
    return 0;
}

// Путь от АЦП к пину pin через селекторы и смесители; path[0] - АЦП.
bool findInPath(int nid, int pin, int depth, u8* path, int& plen) {
    if (depth > 5) return false;
    Widget* w = findWidget(nid);
    if (!w) return false;
    if (nid == pin) { path[plen++] = (u8)nid; return true; }
    if (w->type != WT_ADC && w->type != WT_MIXER && w->type != WT_SELECTOR) return false;
    for (int i = 0; i < w->connCount; ++i) {
        int save = plen;
        path[plen++] = (u8)nid;
        if (findInPath(w->conn[i], pin, depth + 1, path, plen)) { w->sel = (u8)i; return true; }
        plen = save;
    }
    return false;
}

// Все входы, до которых есть путь. Какой слушать, решает input::choose: штекер в микрофонном
// гнезде меняет ответ на ходу, как у наушников.
constexpr int MAX_IN = 6;
constexpr int MIC_BOOST = 80;                    // четверти децибела: на нуле встроенный едва слышно
constexpr u32 IN_FMT = (1u << 4) | 1u, IN_TAG = 2;   // 48 кГц, 16 бит, стерео
struct Input { u8 path[8]; int len; input::Source src; };   // path[0] - АЦП, последний - пин
Input g_in[MAX_IN]; int g_nin = 0, g_inNow = -1;
u64 g_inTick = 0;

bool pinPlugged(int nid) {
    u32 v = 0;
    return codecCmd(g_codec, nid, 0xF0900, 0, &v) && (v >> 31);
}

// Усиление на входе: ноль плюс добавка, у смесителя открыт только наш провод.
void openInput(int nid, int& boost) {
    Widget* w = findWidget(nid);
    if (!w) return;
    codecCmd(g_codec, nid, VERB_SET_POWER, 0, nullptr);
    if (w->type == WT_SELECTOR || (w->type == WT_ADC && w->connCount > 1)) codecCmd(g_codec, nid, VERB_SET_CONN_SEL, w->sel, nullptr);
    if (w->caps & (1u << 2)) codecCmd(g_codec, nid, VERB_SET_AMP, 0xB000 | input::gainStep(ampCaps(w, PARAM_AMP_OUT), boost), nullptr);
    if (!(w->caps & (1u << 1))) return;
    const u32 caps = ampCaps(w, PARAM_AMP_IN);
    const u32 gain = input::gainStep(caps, boost);
    const int n = w->type == WT_MIXER ? w->connCount : 1;
    for (int i = 0; i < n; ++i) {
        const bool on = w->type != WT_MIXER || i == w->sel;
        const u32 idx = w->type == WT_SELECTOR || w->type == WT_ADC ? w->sel : (u32)i;
        codecCmd(g_codec, nid, VERB_SET_AMP, 0x7000 | (idx << 8) | (on ? gain : 0x80), nullptr);
    }
}

void selectInput(int k) {
    Input& in = g_in[k];
    u8 tmp[8]; int tl = 0;
    findInPath(in.path[0], in.path[in.len - 1], 0, tmp, tl);     // расставить sel по этому пути
    int boost = in.src.kind == input::LINE ? 0 : MIC_BOOST;
    const int want = boost;
    for (int i = 0; i < in.len; ++i) openInput(in.path[i], boost);
    const int adc = in.path[0], pin = in.path[in.len - 1];
    // Микрофону в гнезде нужно питание: VREF 80%, если пин его умеет.
    const bool vref = in.src.kind != input::LINE && (getParam(pin, PARAM_PIN_CAP) & (1u << 10));
    codecCmd(g_codec, pin, VERB_SET_PIN_CTL, vref ? 0x24 : 0x20, nullptr);
    if (g_adc >= 0 && g_adc != adc) codecCmd(g_codec, g_adc, VERB_SET_STREAM, 0, nullptr);
    codecCmd(g_codec, adc, VERB_SET_FORMAT, IN_FMT, nullptr);
    codecCmd(g_codec, adc, VERB_SET_STREAM, IN_TAG << 4, nullptr);
    g_adc = adc; g_inPin = pin; g_inKind = in.src.kind; g_inNow = k;
    klog::f("hda: запись: %s, гнездо %d, АЦП %d, усиление +%d дБ\n", captureInputName(), pin, adc, (want - boost) / 4);
}

void setupCapturePath() {
    g_adc = g_inPin = -1; g_inKind = 0; g_nin = 0; g_inNow = -1;
    for (int p = 0; p < g_nwid && g_nin < MAX_IN; ++p) {
        if (g_wid[p].type != WT_PIN) continue;
        const int nid = g_wid[p].nid, kind = inPinKind(nid);
        if (!kind) continue;
        for (int a = 0; a < g_nwid; ++a) {
            if (g_wid[a].type != WT_ADC || (g_wid[a].caps & (1u << 9))) continue;   // бит 9 - цифровой вход SPDIF
            Input& in = g_in[g_nin];
            in.len = 0;
            if (!findInPath(g_wid[a].nid, nid, 0, in.path, in.len)) continue;
            u32 cfg = 0;
            codecCmd(g_codec, nid, VERB_GET_CFG_DEF, 0, &cfg);
            in.src = input::Source();
            in.src.kind = kind;
            in.src.sense = kind != input::BUILTIN && (getParam(nid, PARAM_PIN_CAP) & 0x4) && !(cfg & 0x100);
            in.src.present = in.src.sense && pinPlugged(nid);
            ++g_nin;
            break;
        }
    }
    input::Source s[MAX_IN];
    for (int i = 0; i < g_nin; ++i) s[i] = g_in[i].src;
    const int k = input::choose(s, g_nin);
    if (k >= 0) selectInput(k);
}

// Зовёт только поток звука: команды кодеку идут по одной.
void pollInput() {
    if (g_nin < 2 || g_adc < 0) return;
    const u64 hz = pit::hz() ? pit::hz() : 100, now = pit::ticks();
    if (now - g_inTick < hz / 2) return;
    g_inTick = now;
    input::Source s[MAX_IN];
    for (int i = 0; i < g_nin; ++i) {
        if (g_in[i].src.sense) g_in[i].src.present = pinPlugged(g_in[i].path[g_in[i].len - 1]);
        s[i] = g_in[i].src;
    }
    const int k = input::choose(s, g_nin);
    if (k >= 0 && k != g_inNow) selectInput(k);
}

// Все выходные гнёзда, а не одно лучшее: иначе на ноутбуке звук только в динамиках,
// а наушники молчат (Dell M6400: динамик 0x0d, наушники 0x0a). Каждое гнездо - в журнал:
// по нему видно, что BIOS записал в конфигурацию кодека.
void setupExtraOutputs() {
    g_nxdac = 0;
    for (int i = 0; i < g_nwid; ++i) {
        if (g_wid[i].type != WT_PIN) continue;
        int nid = g_wid[i].nid;
        u32 cfg = 0;
        codecCmd(g_codec, nid, VERB_GET_CFG_DEF, 0, &cfg);
        int sc = pinScore(nid);
        klog::f("hda:   гнездо %d: конфигурация %08x, %s\n", nid, cfg,
                nid == g_pin ? "главный выход" : sc ? "выход" : "не выход");
        if (!sc || nid == g_pin) continue;
        u8 path[8]; int plen = 0;
        if (!findDac(nid, 0, path, plen)) continue;
        for (int k = 0; k < plen; ++k) {
            codecCmd(g_codec, path[k], VERB_SET_POWER, 0, nullptr);
            unmute(path[k]);
        }
        codecCmd(g_codec, nid, VERB_SET_PIN_CTL, 0x40 | 0x80, nullptr);
        codecCmd(g_codec, nid, VERB_SET_EAPD, 0x02, nullptr);
        int dac = path[plen - 1];
        bool seen = dac == g_dac;
        for (int k = 0; k < g_nxdac; ++k) seen = seen || g_xdac[k] == dac;
        if (!seen && g_nxdac < MAX_XDAC) g_xdac[g_nxdac++] = dac;
    }
}

// Наушники вставили - динамики молчат, вынули - снова играют. Гнёзда делим по
// конфигурации BIOS: динамик = устройство 1 и подключение "встроено" (2), наушники =
// устройство 2 с настоящим гнездом (не 2) и с датчиком штекера (бит 2 в PIN_CAP).
// Прерывания по штекеру (unsolicited) не заводим: опрос раз в 300 мс из pump.
constexpr int MAX_JACK = 4;
constexpr u32 JACK_POLL_MS = 300;
constexpr u32 JACK_VERB_SENSE = 0xF0900, JACK_PRESENT = 1u << 31;
int g_spk[MAX_JACK]; int g_nspk = 0;
int g_hp[MAX_JACK];  int g_nhp = 0;
int g_hpIn = -1;            // -1 ещё не смотрели, 0 нет, 1 вставлены
u64 g_jackTick = 0;
JackFilter g_jack;

void findJacks() {
    g_nspk = g_nhp = 0; g_hpIn = -1; g_jack = JackFilter();
    for (int i = 0; i < g_nwid; ++i) {
        if (g_wid[i].type != WT_PIN) continue;
        int nid = g_wid[i].nid;
        if (!pinScore(nid)) continue;
        u32 cfg = 0;
        codecCmd(g_codec, nid, VERB_GET_CFG_DEF, 0, &cfg);
        u32 conn = (cfg >> 30) & 0x3, dev = (cfg >> 20) & 0xF;
        if (dev == 1 && conn == 2 && g_nspk < MAX_JACK) g_spk[g_nspk++] = nid;
        else if (dev == 2 && conn != 2 && (getParam(nid, PARAM_PIN_CAP) & 0x4) && g_nhp < MAX_JACK) g_hp[g_nhp++] = nid;
    }
    if (g_nspk && g_nhp) klog::f("hda: динамиков %d, гнёзд наушников %d - динамик молчит, пока вставлены наушники\n", g_nspk, g_nhp);
}

void pollJack() {
    if (!g_nspk || !g_nhp) return;
    u64 hz = pit::hz() ? pit::hz() : 100;
    u64 now = pit::ticks();
    if (g_hpIn >= 0 && now - g_jackTick < JACK_POLL_MS * hz / 1000) return;
    g_jackTick = now;
    int in = 0;
    for (int i = 0; i < g_nhp; ++i) {
        u32 sense = 0;
        if (codecCmd(g_codec, g_hp[i], JACK_VERB_SENSE, 0, &sense) && (sense & JACK_PRESENT)) in = 1;
    }
    if (!g_jack.sample(in)) return;
    in = g_jack.plugged();
    g_hpIn = in;
    for (int i = 0; i < g_nspk; ++i)
        codecCmd(g_codec, g_spk[i], VERB_SET_PIN_CTL, in ? 0x00 : 0x40, nullptr);
    // Дребезжит само гнездо: играют и динамик, и наушники, тишина хуже.
    if (g_jack.broken()) { g_nhp = 0; klog::f("hda: датчик наушников дребезжит, больше его не слушаю, играют все выходы\n"); return; }
    klog::f("hda: наушники %s, динамик %s\n", in ? "вставлены" : "вынуты", in ? "выключен" : "включён");
}

// У кодеков IDT (92HD71B и родня) усилитель динамиков на Dell включается ножкой GPIO0,
// а не битом EAPD на гнезде: так делает и Linux (patch_stac92hd71bxx). Без этого поток
// идёт, а в динамиках тишина.
void idtAmpOn(int afg) {
    if ((g_vendor >> 16) != 0x111D && (g_vendor >> 16) != 0x8384) return;
    u32 gpio = getParam(afg, 0x11);
    if (!(gpio & 0xFF)) return;
    codecCmd(g_codec, afg, 0x71600, 0x01, nullptr);   // маска
    codecCmd(g_codec, afg, 0x71700, 0x01, nullptr);   // направление: выход
    codecCmd(g_codec, afg, 0x71500, 0x01, nullptr);   // данные: включено
    klog::f("hda: кодек IDT, GPIO0 поднят (усилитель динамиков)\n");
}

// Кодек HDMI встроенной графики Intel (8086:28xx). Аналоговых гнёзд у него нет, поэтому
// обычный подбор выхода его не берёт. Порядок как в Linux patch_hdmi.c (Haswell и новее):
// открыть все выводы и преобразователи, каждому выводу дать преобразователь на всех
// его устройствах, включить цифровой выход, два канала и кадр AudioInfoFrame.
constexpr u32 VERB_GET_PIN_SENSE = 0xF0900, VERB_SET_DIGI1 = 0x70D00, VERB_SET_CVT_CHAN = 0x72D00;
constexpr u32 VERB_SET_ASP_MAP = 0x73400, VERB_SET_DEV_SEL = 0x73500;
constexpr u32 VERB_SET_DIP_INDEX = 0x73000, VERB_SET_DIP_DATA = 0x73100, VERB_SET_DIP_XMIT = 0x73200;
constexpr u32 VERB_INTEL_GET = 0xF8100, VERB_INTEL_SET = 0x78100;
constexpr u32 PARAM_DEVLIST_LEN = 0x15;
constexpr int INTEL_VENDOR_NID = 0x08;
constexpr u32 INTEL_EN_ALL = 0x01, INTEL_EN_DP12 = 0x02;
constexpr u32 PINCAP_HDMI = 1u << 7, PINCAP_DP = 1u << 24;
constexpr u32 SENSE_PRESENT = 1u << 31, SENSE_ELDV = 1u << 30;
constexpr u32 DIGI_ENABLE = 0x01, DIP_XMIT_BEST = 0xC0;

bool isIntelHdmi() { return (g_vendor >> 16) == 0x8086 && ((g_vendor >> 8) & 0xFF) == 0x28; }

void hdmiInfoFrame(int pin) {
    // Тип 0x84, версия 1, длина 10; PB1 = 1 (два канала), остальное по умолчанию.
    u8 f[14] = { 0x84, 0x01, 0x0A, 0x00, 0x01 };
    u8 sum = 0;
    for (u8 b : f) sum = (u8)(sum + b);
    f[3] = (u8)(0x100 - sum);
    codecCmd(g_codec, pin, VERB_SET_DIP_INDEX, 0, nullptr);
    for (u8 b : f) codecCmd(g_codec, pin, VERB_SET_DIP_DATA, b, nullptr);
    codecCmd(g_codec, pin, VERB_SET_DIP_XMIT, DIP_XMIT_BEST, nullptr);
}

void hdmiRoutePin(int pin, int cvt) {
    Widget* w = findWidget(pin);
    int sel = 0;
    if (w) for (int i = 0; i < w->connCount; ++i) if (w->conn[i] == cvt) sel = i;
    u32 devs = getParam(pin, PARAM_DEVLIST_LEN) & 0x3F;
    for (u32 d = 0; d <= devs; ++d) {
        if (devs) codecCmd(g_codec, pin, VERB_SET_DEV_SEL, d, nullptr);
        codecCmd(g_codec, pin, VERB_SET_CONN_SEL, (u32)sel, nullptr);
    }
    if (devs) codecCmd(g_codec, pin, VERB_SET_DEV_SEL, 0, nullptr);
    codecCmd(g_codec, pin, VERB_SET_POWER, 0, nullptr);
    unmute(pin);
    codecCmd(g_codec, pin, VERB_SET_PIN_CTL, 0x40, nullptr);
    hdmiInfoFrame(pin);
}

bool setupHdmiPath(int afg) {
    u32 v = 0;
    if (codecCmd(g_codec, INTEL_VENDOR_NID, VERB_INTEL_GET, 0, &v) && v != 0xFFFFFFFF) {
        codecCmd(g_codec, INTEL_VENDOR_NID, VERB_INTEL_SET, (v | INTEL_EN_ALL | INTEL_EN_DP12) & 0xFF, nullptr);
        msleep(5);
        enumerateWidgets(afg);
    }
    int cvt = -1;
    for (int i = 0; i < g_nwid && cvt < 0; ++i) if (g_wid[i].type == WT_DAC) cvt = g_wid[i].nid;
    if (cvt < 0) return false;
    int present = -1, pins = 0;
    for (int i = 0; i < g_nwid; ++i) {
        if (g_wid[i].type != WT_PIN) continue;
        int pin = g_wid[i].nid;
        u32 cap = getParam(pin, PARAM_PIN_CAP);
        if (!(cap & (PINCAP_HDMI | PINCAP_DP))) continue;
        u32 sense = 0;
        codecCmd(g_codec, pin, VERB_GET_PIN_SENSE, 0, &sense);
        klog::f("hda:   HDMI вывод %d: возможности %08x, есть %d, ELD %d\n", pin, cap,
                (sense & SENSE_PRESENT) != 0, (sense & SENSE_ELDV) != 0);
        hdmiRoutePin(pin, cvt);
        if ((sense & SENSE_PRESENT) && present < 0) present = pin;
        if (g_pin < 0) g_pin = pin;
        ++pins;
    }
    if (!pins) return false;
    if (present >= 0) g_pin = present;
    g_dac = cvt;
    codecCmd(g_codec, cvt, VERB_SET_POWER, 0, nullptr);
    unmute(cvt);
    codecCmd(g_codec, cvt, VERB_SET_CVT_CHAN, 1, nullptr);               // два канала
    codecCmd(g_codec, cvt, VERB_SET_ASP_MAP, 0x00, nullptr);             // канал 0 в слот 0
    codecCmd(g_codec, cvt, VERB_SET_ASP_MAP, 0x11, nullptr);             // канал 1 в слот 1
    codecCmd(g_codec, cvt, VERB_SET_DIGI1, DIGI_ENABLE, nullptr);
    klog::f("hda: кодек HDMI Intel, выводов %d, преобразователь %d, главный вывод %d%s\n",
            pins, cvt, g_pin, present >= 0 ? "" : " (монитор не отозвался)");
    return true;
}

bool setupCodecPath() {
    u32 sub = getParam(0, PARAM_SUBNODES);
    int fgStart = (int)((sub >> 16) & 0xFF), fgCount = (int)(sub & 0xFF);
    int afg = -1;
    for (int i = 0; i < fgCount; ++i) {
        int nid = fgStart + i;
        if ((getParam(nid, PARAM_FG_TYPE) & 0x7F) == 0x01) { afg = nid; break; }
    }
    if (afg < 0) return false;
    g_afg = afg;

    codecCmd(g_codec, afg, VERB_SET_POWER, 0, nullptr);
    msleep(10);
    enumerateWidgets(afg);
    if (isIntelHdmi()) { g_nxdac = 0; return setupHdmiPath(afg); }

    int best = -1, bestScore = 0;
    for (int i = 0; i < g_nwid; ++i) {
        if (g_wid[i].type != WT_PIN) continue;
        int sc = pinScore(g_wid[i].nid);
        if (sc > bestScore) { bestScore = sc; best = g_wid[i].nid; }
    }
    if (best < 0) return false;

    u8 path[8]; int plen = 0;
    if (!findDac(best, 0, path, plen)) return false;

    g_pin = best;
    g_dac = path[plen - 1];

    for (int i = 0; i < plen; ++i) {
        codecCmd(g_codec, path[i], VERB_SET_POWER, 0, nullptr);
        unmute(path[i]);
    }

    codecCmd(g_codec, g_pin, VERB_SET_PIN_CTL, 0x40 | 0x80, nullptr);
    codecCmd(g_codec, g_pin, VERB_SET_EAPD, 0x02, nullptr);
    setupExtraOutputs();
    findJacks();
    idtAmpOn(afg);
    setupCapturePath();
    return true;
}

inline u32 inReg(u32 off) { return SD_BASE + off; }   // входной поток 0

// Входной поток готовим сразу, а запускаем только по captureStart: пока никто не
// пишет, карта не гоняет DMA зря.
void setupCaptureStream(u32 iss) {
    g_capOn = false;
    if (!iss || g_adc < 0) { g_adc = -1; return; }
    if (!g_inRing) {
        u64 pages = (RING_BYTES + 4095) / 4096 + 1;
        u64 phys = pmm::allocContiguous(pages);
        if (!phys) { g_adc = -1; return; }
        g_inRingPhys = phys;
        g_inRing = static_cast<u8*>(pmm::phys2virt(phys));
        g_inBdlPhys = phys + RING_BYTES;
        g_inBdl = static_cast<BdlEntry*>(pmm::phys2virt(g_inBdlPhys));
    }
    if (!g_capFifo) {
        u64 pages = (CAP_FIFO_BYTES + 4095) / 4096;
        u64 phys = pmm::allocContiguous(pages);
        if (!phys) { g_adc = -1; return; }
        g_capFifo = static_cast<u8*>(pmm::phys2virt(phys));
    }
    memset(g_inRing, 0, RING_BYTES);
    for (u32 i = 0; i < BDL_ENTRIES; ++i) {
        g_inBdl[i].addr = g_inRingPhys + i * CHUNK_BYTES;
        g_inBdl[i].len = CHUNK_BYTES;
        g_inBdl[i].flags = 0;
    }
    flushRange(g_inBdl, BDL_ENTRIES * sizeof(BdlEntry));

    w8(inReg(SD_CTL), 0x01);
    for (int i = 0; i < 1000 && !(r8(inReg(SD_CTL)) & 0x01); ++i) spin(1);
    w8(inReg(SD_CTL), 0x00);
    for (int i = 0; i < 1000 && (r8(inReg(SD_CTL)) & 0x01); ++i) spin(1);
    w32(inReg(SD_CBL), RING_BYTES);
    w16(inReg(SD_LVI), (u16)(BDL_ENTRIES - 1));
    w32(inReg(SD_BDPL), (u32)(g_inBdlPhys & 0xFFFFFFFF));
    w32(inReg(SD_BDPU), (u32)(g_inBdlPhys >> 32));
    w16(inReg(SD_FMT), (u16)IN_FMT);
    codecCmd(g_codec, g_adc, VERB_SET_FORMAT, IN_FMT, nullptr);
    u32 ctl = r32(inReg(SD_CTL)) & 0x000FFFFF;
    w32(inReg(SD_CTL), ctl | (IN_TAG << 20));
    codecCmd(g_codec, g_adc, VERB_SET_STREAM, IN_TAG << 4, nullptr);
    w8(inReg(SD_STS), 0x1C);
}

// Перекладывает новое из кольца карты в программный буфер. Зовётся из pump().
void captureDrain() {
    if (!g_capOn) return;
    u32 lpib = r32(inReg(SD_LPIB)) % RING_BYTES;
    lpib -= lpib % BYTES_PER_FRAME;
    u32 peak = g_capPeak;
    while (g_inReadPos != lpib) {
        u32 end = lpib > g_inReadPos ? lpib : RING_BYTES;
        u32 n = end - g_inReadPos;
        flushRange(g_inRing + g_inReadPos, n);
        const i16* smp = reinterpret_cast<const i16*>(g_inRing + g_inReadPos);
        for (u32 k = 0; k < n / 2; ++k) { i32 v = smp[k]; if (v < 0) v = -v; if ((u32)v > peak) peak = (u32)v; }
        u32 used = (g_capHead + CAP_FIFO_BYTES - g_capTail) % CAP_FIFO_BYTES;
        if (used + n >= CAP_FIFO_BYTES) {         // никто не читает: старое выбрасываем
            ++g_capOverruns;
            g_capTail = (g_capTail + n + BYTES_PER_FRAME) % CAP_FIFO_BYTES;
        }
        for (u32 off = 0; off < n; ) {
            u32 run = CAP_FIFO_BYTES - g_capHead;
            if (run > n - off) run = n - off;
            memcpy(g_capFifo + g_capHead, g_inRing + g_inReadPos + off, run);
            g_capHead = (g_capHead + run) % CAP_FIFO_BYTES;
            off += run;
        }
        g_inReadPos = end % RING_BYTES;
    }
    g_capPeak = peak;
}

bool setupStream() {
    if (!g_ring) {
        u64 pages = (RING_BYTES + 4095) / 4096 + 1;
        u64 phys = pmm::allocContiguous(pages);
        if (!phys) return false;
        g_ringPhys = phys;
        g_ring = static_cast<u8*>(pmm::phys2virt(phys));
        g_bdlPhys = phys + RING_BYTES;
        g_bdl = static_cast<BdlEntry*>(pmm::phys2virt(g_bdlPhys));
    }
    memset(g_ring, 0, RING_BYTES);
    for (u32 i = 0; i < BDL_ENTRIES; ++i) {
        g_bdl[i].addr = g_ringPhys + i * CHUNK_BYTES;
        g_bdl[i].len = CHUNK_BYTES;
        g_bdl[i].flags = 0;
    }
    flushRange(g_ring, RING_BYTES);
    flushRange(g_bdl, BDL_ENTRIES * sizeof(BdlEntry));

    u16 gcap = r16(REG_GCAP);
    u32 iss = (gcap >> 8) & 0xF;
    g_outStream = iss;

    w8(sdReg(SD_CTL), 0x01);
    for (int i = 0; i < 1000 && !(r8(sdReg(SD_CTL)) & 0x01); ++i) spin(1);
    w8(sdReg(SD_CTL), 0x00);
    for (int i = 0; i < 1000 && (r8(sdReg(SD_CTL)) & 0x01); ++i) spin(1);

    w32(sdReg(SD_CBL), RING_BYTES);
    w16(sdReg(SD_LVI), (u16)(BDL_ENTRIES - 1));
    w32(sdReg(SD_BDPL), (u32)(g_bdlPhys & 0xFFFFFFFF));
    w32(sdReg(SD_BDPU), (u32)(g_bdlPhys >> 32));

    constexpr u16 FMT = (1u << 4) | 1u;
    w16(sdReg(SD_FMT), FMT);
    codecCmd(g_codec, g_dac, VERB_SET_FORMAT, FMT, nullptr);
    for (int k = 0; k < g_nxdac; ++k) codecCmd(g_codec, g_xdac[k], VERB_SET_FORMAT, FMT, nullptr);

    constexpr u32 TAG = 1;
    u32 ctl = r32(sdReg(SD_CTL)) & 0x000FFFFF;
    w32(sdReg(SD_CTL), ctl | (TAG << 20));
    codecCmd(g_codec, g_dac, VERB_SET_STREAM, (TAG << 4) | 0, nullptr);
    for (int k = 0; k < g_nxdac; ++k) codecCmd(g_codec, g_xdac[k], VERB_SET_STREAM, (TAG << 4) | 0, nullptr);

    w8(sdReg(SD_STS), 0x1C);
    w8(sdReg(SD_CTL), (u8)(r8(sdReg(SD_CTL)) | 0x02));
    g_writePos = 0;
    setupCaptureStream(iss);
    return true;
}
}

u32 dbg(int i) {
    if (!g_mmio) return 0xDEAD0000;
    switch (i) {
        case 0: return r32(REG_GCTL);
        case 1: return r16(REG_STATESTS);
        case 2: return r8(REG_CORBCTL);
        case 3: return r8(REG_RIRBCTL);
        case 4: return r16(REG_CORBWP);
        case 5: return r16(REG_CORBRP);
        case 6: return r16(REG_RIRBWP);
        case 7: return (u32)(g_codec + 1);
        case 8: return (u32)g_nwid;
        case 9: return r32(sdReg(SD_LPIB));
        case 10: return r32(sdReg(SD_CTL));
        case 11: return g_rirb ? (u32)g_rirb[1] : 0;
        case 12: return r16(REG_GCAP);
        case 13: return g_writePos;
        case 14: {
            u32 peak = 0;
            const i16* p = reinterpret_cast<const i16*>(g_ring);
            for (u32 i = 0; i < RING_BYTES / 2; ++i) {
                i32 v = p[i]; if (v < 0) v = -v;
                if ((u32)v > peak) peak = (u32)v;
            }
            return peak;
        }
        case 15: return g_fills;
        default: return 0;
    }
}

u32 codecVendor() { return g_vendor; }

bool captureAvailable() { return g_ready && g_adc >= 0; }
const char* captureInputName() {
    switch (g_inKind) {
        case 1: return "микрофон в гнезде";
        case 2: return "встроенный микрофон";
        case 3: return "линейный вход";
        default: return "нет входа";
    }
}
bool captureStart() {
    if (!captureAvailable()) return false;
    if (g_capOn) return true;
    g_capHead = g_capTail = 0; g_capPeak = 0; g_capOverruns = 0;
    g_inReadPos = r32(inReg(SD_LPIB)) % RING_BYTES;
    g_inReadPos -= g_inReadPos % BYTES_PER_FRAME;
    w8(inReg(SD_STS), 0x1C);
    w8(inReg(SD_CTL), (u8)(r8(inReg(SD_CTL)) | 0x02));
    g_capOn = true;
    return true;
}
void captureStop() {
    if (!g_capOn) return;
    g_capOn = false;
    if (g_mmio) w8(inReg(SD_CTL), (u8)(r8(inReg(SD_CTL)) & ~0x02u));
}
bool capturing() { return g_capOn; }
u32 captureRead(i16* out, u32 frames) {
    u32 used = (g_capHead + CAP_FIFO_BYTES - g_capTail) % CAP_FIFO_BYTES;
    u32 n = used / BYTES_PER_FRAME;
    if (n > frames) n = frames;
    u8* dst = reinterpret_cast<u8*>(out);
    u32 bytes = n * BYTES_PER_FRAME;
    for (u32 off = 0; off < bytes; ) {
        u32 run = CAP_FIFO_BYTES - g_capTail;
        if (run > bytes - off) run = bytes - off;
        memcpy(dst + off, g_capFifo + g_capTail, run);
        g_capTail = (g_capTail + run) % CAP_FIFO_BYTES;
        off += run;
    }
    return n;
}
u32 capturePeak() { u32 p = g_capPeak; g_capPeak = 0; return p; }
u32 captureOverruns() { return g_capOverruns; }
u32 captureDmaPos() { return g_mmio && g_adc >= 0 ? r32(inReg(SD_LPIB)) : 0; }
int outputPin() { return g_pin; }
int outputDac() { return g_dac; }
bool ready() { return g_ready; }
int headphones() { return g_ready ? g_hpIn : -1; }
const char* name() { return g_name; }

namespace {
bool isCavs(const pci::Device& d) { return d.vendor == 0x8086 && d.classCode == 0x04 && d.subclass == 0x01; }
bool isGpuAudio(const pci::Device& d) {
    return d.vendor == 0x10DE || d.vendor == 0x1002;
}

constexpr int MAX_DEV = 8;
pci::Device g_devs[MAX_DEV];
char g_devName[MAX_DEV][40];
int  g_ndevs = 0;
int  g_cur = -1;

char g_nameBuf[40];
const char* describeInto(char* g_nameBuf, const pci::Device& d) {
    const char* mk = "HD Audio";
    switch (d.vendor) {
        case 0x8086: mk = isCavs(d) ? "Intel cAVS" : "Intel HDA"; break;
        case 0x1022: mk = "AMD HDA";    break;
        case 0x1002: mk = "AMD HDMI";   break;
        case 0x10DE: mk = "NVIDIA HDMI";break;
        case 0x1106: mk = "VIA HDA";    break;
    }
    int n = 0;
    while (mk[n] && n < 20) { g_nameBuf[n] = mk[n]; ++n; }
    g_nameBuf[n++] = ' '; g_nameBuf[n++] = '(';
    const char* hex = "0123456789ABCDEF";
    for (int sh = 12; sh >= 0; sh -= 4) g_nameBuf[n++] = hex[(d.vendor >> sh) & 0xF];
    g_nameBuf[n++] = ':';
    for (int sh = 12; sh >= 0; sh -= 4) g_nameBuf[n++] = hex[(d.device >> sh) & 0xF];
    g_nameBuf[n++] = ')';
    g_nameBuf[n] = 0;
    return g_nameBuf;
}

// Intel cAVS (Skylake и новее), выставленный как "Multimedia audio controller" (класс
// 04/01): у контроллера есть DSP, но обычный интерфейс HDA на месте. Linux
// (snd-hda-intel) ведёт его как HDA, если на плате нет цифровых микрофонов. Так на
// мини-ПК панели Мостех (Raptor Lake-P). Порядок ниже из Linux hda_intel.c.
constexpr u8  PCI_CGCTL = 0x48;
constexpr u32 CGCTL_MISCBDCGE = 1u << 6;
constexpr u32 REG_LLCH = 0x14;
constexpr u32 ML_CAP_ID = 2, ML_BASE = 0x40, ML_LCAP = 0x00, ML_LCTL = 0x04;
constexpr u32 LCTL_SPA = 1u << 16, LCTL_CPA = 1u << 23, LCTL_SCF = 0xF;


void cgctlMisc(const pci::Device& d, bool on) {
    u32 v = pci::read32(d.bus, d.slot, d.func, PCI_CGCTL);
    pci::write32(d.bus, d.slot, d.func, PCI_CGCTL, on ? (v | CGCTL_MISCBDCGE) : (v & ~CGCTL_MISCBDCGE));
}

bool linkPower(u32 lctl, bool up) {
    u32 v = r32(lctl);
    w32(lctl, up ? (v | LCTL_SPA) : (v & ~LCTL_SPA));
    for (int i = 0; i < 50; ++i) {
        if (((r32(lctl) & LCTL_CPA) != 0) == up) return true;
        spin(10);
    }
    return false;
}

// Частота линии к кодекам: после сброса бывает 6 МГц, кодеки на ней молчат.
void initLinkClock() {
    u32 off = r16(REG_LLCH), ml = 0;
    for (int guard = 0; off && off < 0x3F00 && guard < 10; ++guard) {
        u32 cap = r32(off);
        if (cap == 0xFFFFFFFFu) break;
        if (((cap >> 16) & 0xFFF) == ML_CAP_ID) { ml = off; break; }
        off = cap & 0xFFFF;
    }
    if (!ml) return;
    u32 lctl = ml + ML_BASE + ML_LCTL;
    u32 v = r32(lctl);
    if (v & LCTL_SCF) return;
    if (((v & LCTL_SPA) != 0) != ((v & LCTL_CPA) != 0)) return;
    bool down = linkPower(lctl, false);
    spin(100);
    if (down) {
        u32 caps = r32(ml + ML_BASE + ML_LCAP);
        static const int PREF[] = { 2, 3, 1, 4, 5 };
        u32 scf = 0;
        for (int b : PREF) if (caps & (1u << b)) { scf = (u32)b; break; }
        w32(lctl, (r32(lctl) & ~LCTL_SCF) | scf);
    }
    linkPower(lctl, true);
    spin(100);
}

bool bringUp(const pci::Device& dev) {
    g_mmio = nullptr; g_ready = false;
    g_codec = -1; g_dac = -1; g_pin = -1; g_vendor = 0; g_nwid = 0;
    g_capOn = false; g_adc = -1; g_inPin = -1; g_inKind = 0; g_nin = 0; g_inNow = -1;

    u64 base = pci::bar(dev, 0);
    if (!base) { g_name = "нет BAR"; return false; }
    pci::enableBusMaster(dev);
    if (dev.vendor == 0x8086) {
        u32 v = pci::read32(dev.bus, dev.slot, dev.func, 0x44);
        pci::write32(dev.bus, dev.slot, dev.func, 0x44, v & ~0x07u);
        v = pci::read32(dev.bus, dev.slot, dev.func, 0x78);
        pci::write32(dev.bus, dev.slot, dev.func, 0x78, v & ~(1u << 11));
    }
    g_mmio = static_cast<volatile u8*>(vmm::mapMmio(base, 0x4000));
    if (!g_mmio) { g_name = "нет MMIO"; return false; }

    bool cavs = isCavs(dev);
    // Кодек HDMI появится на линии, только если видеочасть его питает и будит (как
    // делает i915 для snd-hda-intel). Без этого у мини-ПК Мостеха "нет кодеков".
    bool igpu = cavs && igpu_audio::prepare();
    if (igpu) { igpu_audio::enableOutputs(); igpu_audio::codecWake(true); }
    if (cavs) cgctlMisc(dev, false);     // на время сброса, как в Linux
    w32(REG_GCTL, r32(REG_GCTL) & ~1u);
    for (int i = 0; i < 1000 && (r32(REG_GCTL) & 1); ++i) spin(1);
    w32(REG_GCTL, r32(REG_GCTL) | 1u);
    for (int i = 0; i < 1000 && !(r32(REG_GCTL) & 1); ++i) spin(1);
    if (!(r32(REG_GCTL) & 1)) { if (cavs) cgctlMisc(dev, true); g_name = "не сбрасывается"; return false; }
    spin(600);
    if (cavs) { cgctlMisc(dev, true); initLinkClock(); spin(600); }

    u16 states = r16(REG_STATESTS);
    if (igpu) igpu_audio::codecWake(false);
    klog::f("hda: кодеки на линии: %04x\n", states);
    if (!states) { g_name = "нет кодеков"; return false; }
    w32(REG_INTCTL, 0);

    if (!setupRings()) { g_name = "не поднялись кольца"; return false; }

    for (int c = 0; c < 15; ++c) {
        if (!(states & (1u << c))) continue;
        g_codec = c;
        u32 v = getParam(0, PARAM_VENDOR);
        if (!v || v == 0xFFFFFFFF) continue;
        g_vendor = v;
        if (setupCodecPath()) break;
        g_codec = -1;
    }
    if (g_codec < 0) { g_name = "кодек не отвечает"; return false; }
    if (!setupStream()) { g_name = "поток не запустился"; return false; }

    g_dev = dev;
    g_name = describeInto(g_nameBuf, dev);
    g_ready = true;
    return true;
}
}

bool init() {
    g_ndevs = pci::findAll(0x04, 0x03, 0xFF, g_devs, MAX_DEV);
    {
        pci::Device more[MAX_DEV];
        int n = pci::findAll(0x04, 0x01, 0xFF, more, MAX_DEV);
        for (int i = 0; i < n && g_ndevs < MAX_DEV; ++i) if (isCavs(more[i])) g_devs[g_ndevs++] = more[i];
    }
    if (g_ndevs == 0) { g_name = "не найдена"; klog::f("hda: звуковых контроллеров PCI нет\n"); return false; }
    for (int i = 0; i < g_ndevs; ++i) {
        describeInto(g_devName[i], g_devs[i]);
        klog::f("hda: %s на %02x:%02x.%d, класс %02x/%02x\n", g_devName[i], g_devs[i].bus, g_devs[i].slot,
                g_devs[i].func, g_devs[i].classCode, g_devs[i].subclass);
    }

    // Причину отказа раньше знал только g_name, и в отчёт с панели звук не попадал вовсе.
    for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i < g_ndevs; ++i)
            if (isGpuAudio(g_devs[i]) == (pass == 1)) {
                bool ok = bringUp(g_devs[i]);
                if (ok) klog::f("hda: %s готова, кодек %d (%08x), выход: узел %d, ЦАП %d\n",
                                g_devName[i], g_codec, g_vendor, g_pin, g_dac);
                else klog::f("hda: %s не завелась: %s\n", g_devName[i], g_name);
                if (ok) { g_cur = i; return true; }
            }

    g_mmio = nullptr;
    return false;
}

int deviceCount() { return g_ndevs; }
int currentDevice() { return g_cur; }
const char* deviceName(int i) {
    return (i >= 0 && i < g_ndevs) ? g_devName[i] : "";
}
bool deviceIsGpu(int i) { return (i >= 0 && i < g_ndevs) && isGpuAudio(g_devs[i]); }

bool select(int i) {
    if (i < 0 || i >= g_ndevs) return false;
    if (i == g_cur && g_ready) return true;

    bool wasReady = g_ready;
    g_ready = false;
    msleep(5);
    if (wasReady && g_mmio) w8(sdReg(SD_CTL), (u8)(r8(sdReg(SD_CTL)) & ~0x02u));

    if (bringUp(g_devs[i])) { g_cur = i; return true; }

    if (g_cur >= 0 && g_cur != i && bringUp(g_devs[g_cur])) return false;
    g_cur = -1;
    return false;
}

// Тишина в кольце от pos на len байт, с переходом через край.
void silence(u32 pos, u32 len) {
    while (len) {
        u32 run = RING_BYTES - pos < len ? RING_BYTES - pos : len;
        memset(g_ring + pos, 0, run);
        flushRange(g_ring + pos, run);
        pos = (pos + run) % RING_BYTES;
        len -= run;
    }
}

void off() {
    if (!g_ready || !g_mmio) return;
    g_ready = false;
    w8(sdReg(SD_CTL), (u8)(r8(sdReg(SD_CTL)) & ~0x02u));
    captureStop();
}

void pump() {
    if (!g_ready) return;
    captureDrain();
    pollJack();
    pollInput();
    u32 play = r32(sdReg(SD_LPIB)) % RING_BYTES;
    u32 lead = (g_writePos + RING_BYTES - play) % RING_BYTES;
    // Голова записи позади играющего места: поток опоздал. Карта сыграла тишину из
    // защитной полосы; догоняем и прибавляем запас.
    if (lead > msToBytes(LATENCY_MAX_MS + SILENCE_GUARD_MS)) {
        ++g_underruns;
        if (g_latencyMs + LATENCY_STEP_MS <= LATENCY_MAX_MS) g_latencyMs += LATENCY_STEP_MS;
        g_writePos = (play / BYTES_PER_FRAME) * BYTES_PER_FRAME;
        lead = 0;
    }
    u32 want = msToBytes(g_latencyMs);
    if (lead + BYTES_PER_FRAME > want) return;
    u32 avail = want - lead;
    while (avail >= BYTES_PER_FRAME) {
        u32 chunk = avail;
        if (g_writePos + chunk > RING_BYTES) chunk = RING_BYTES - g_writePos;
        u32 frames = chunk / BYTES_PER_FRAME;
        if (!frames) break;
        audio::mixFor(audio::OUT_HDA, reinterpret_cast<i16*>(g_ring + g_writePos), frames);
        flushRange(g_ring + g_writePos, frames * BYTES_PER_FRAME);
        g_writePos = (g_writePos + frames * BYTES_PER_FRAME) % RING_BYTES;
        avail -= frames * BYTES_PER_FRAME;
    }
    silence(g_writePos, msToBytes(SILENCE_GUARD_MS));
    ++g_fills;
}

void setLatencyMs(u32 ms) {
    g_wantLatencyMs = ms < LATENCY_MIN_MS ? LATENCY_MIN_MS : ms > LATENCY_MAX_MS ? LATENCY_MAX_MS : ms;
    g_latencyMs = g_wantLatencyMs;
}
u32 latencyMs() { return g_latencyMs; }
u32 underruns() { return g_underruns; }

[[noreturn]] void thread() {
    for (;;) {
        pump();
        sched::nap();
    }
}
}
