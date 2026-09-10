// ЫвакОС - драйвер Intel High Definition Audio.
//
// Что происходит по шагам:
//   1. находим на PCI класс 04:03, отображаем BAR0, включаем bus master;
//   2. сбрасываем контроллер и ждём, пока кодеки объявятся в STATESTS;
//   3. поднимаем кольца CORB/RIRB - через них идут все команды кодеку;
//   4. обходим граф виджетов кодека и ищем путь "ЦАП → ... → выходной пин";
//   5. настраиваем выходной поток (BDL + формат) и запускаем его навсегда.
//
// Поток крутится постоянно, даже в тишине: так не надо ловить момент запуска на
// каждый писк, а стоит это одного DMA-канала, который читает нули. Заполняет
// кольцо отдельный поток ядра (thread), ориентируясь на LPIB - позицию, до
// которой контроллер уже дочитал.
//
// Честное предупреждение тому, кто полезет сюда дальше: обход графа виджетов
// написан "достаточно, чтобы заработало на моём железе и в QEMU". Спецификация
// разрешает кодекам куда более причудливые схемы (несколько путей до одного
// пина, раздельные усилители на каждом узле), и если на какой-то плате звука
// нет - начинать надо с dump'а виджетов, а не с формата потока.
#include "hda.hpp"
#include "pci.hpp"
#include "../audio/audio.hpp"
#include "../mem/pmm.hpp"
#include "../mem/vmm.hpp"
#include "../cpu/pit.hpp"
#include "../lib/string.h"

namespace yvak::hda {

using namespace yvak;

namespace {

// ---- Регистры контроллера ----
constexpr u32 REG_GCAP      = 0x00;   // 16
constexpr u32 REG_GCTL      = 0x08;   // 32
constexpr u32 REG_STATESTS  = 0x0E;   // 16
constexpr u32 REG_INTCTL    = 0x20;   // 32
constexpr u32 REG_CORBLBASE = 0x40;
constexpr u32 REG_CORBUBASE = 0x44;
constexpr u32 REG_CORBWP    = 0x48;   // 16
constexpr u32 REG_CORBRP    = 0x4A;   // 16
constexpr u32 REG_CORBCTL   = 0x4C;   // 8
constexpr u32 REG_CORBSIZE  = 0x4E;   // 8
constexpr u32 REG_RIRBLBASE = 0x50;
constexpr u32 REG_RIRBUBASE = 0x54;
constexpr u32 REG_RIRBWP    = 0x58;   // 16
constexpr u32 REG_RINTCNT   = 0x5A;   // 16
constexpr u32 REG_RIRBCTL   = 0x5C;   // 8
constexpr u32 REG_RIRBSTS   = 0x5D;   // 8
constexpr u32 REG_RIRBSIZE  = 0x5E;   // 8

// Дескриптор потока: SD[i] по адресу 0x80 + i*0x20.
constexpr u32 SD_BASE = 0x80, SD_STRIDE = 0x20;
constexpr u32 SD_CTL = 0x00, SD_STS = 0x03, SD_LPIB = 0x04, SD_CBL = 0x08;
constexpr u32 SD_LVI = 0x0C, SD_FMT = 0x12, SD_BDPL = 0x18, SD_BDPU = 0x1C;

// ---- Команды кодеку ----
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

// Параметры (GET_PARAMETER)
constexpr u32 PARAM_VENDOR    = 0x00;
constexpr u32 PARAM_SUBNODES  = 0x04;
constexpr u32 PARAM_FG_TYPE   = 0x05;
constexpr u32 PARAM_WIDGET_CAP= 0x09;
constexpr u32 PARAM_PIN_CAP   = 0x0C;
constexpr u32 PARAM_AMP_OUT   = 0x12;
constexpr u32 PARAM_CONN_LEN  = 0x0E;

constexpr int WT_DAC = 0, WT_MIXER = 2, WT_SELECTOR = 3, WT_PIN = 4;

// ---- Кольцевой буфер вывода ----
// 4 куска по 8 КиБ ≈ 170 мс звука. Меньше - рискуем не успеть долить при
// загруженной системе, больше - задержка между "нажал" и "пикнуло".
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
u32  g_outStream = 0;            // индекс дескриптора выходного потока
u32  g_writePos = 0;             // куда микшер пишет следующий кадр (в байтах)
u32  g_fills = 0;                // сколько раз поток доливал буфер (диагностика)

int  g_codec = -1, g_dac = -1, g_pin = -1;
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
    while (pit::ticks() - s < ticks) asm volatile("pause");
}

// Короткая пауза до включения таймера (используется при сбросе контроллера).
void spin(u32 n) { u32 total = n * 1000; for (u32 i = 0; i < total; ++i) asm volatile("pause"); }

// ---- CORB/RIRB ----
// Одна команда кодеку и ответ на неё. Блокирующе: команд тут считанные сотни на
// весь старт системы, городить асинхронность незачем.
bool codecCmd(int codec, int nid, u32 verb, u32 payload, u32* out) {
    if (!g_corb || !g_rirb) return false;
    u32 val = ((u32)codec << 28) | ((u32)nid << 20) | verb | (payload & 0xFF);
    // Команды с 16-битным аргументом (формат, усилитель) кладут его целиком.
    if (verb == VERB_SET_FORMAT || verb == VERB_SET_AMP)
        val = ((u32)codec << 28) | ((u32)nid << 20) | verb | (payload & 0xFFFF);

    u16 wp = (u16)((g_corbWp + 1) % g_corbEntries);
    g_corb[wp] = val;
    g_corbWp = wp;
    w16(REG_CORBWP, wp);

    // Ждём, пока RIRB продвинется. 50 мс с запасом: кодеки отвечают за микросекунды.
    u64 hz = pit::hz() ? pit::hz() : 100;
    u64 deadline = pit::ticks() + (hz / 20 + 2);
    for (;;) {
        u16 rwp = (u16)(r16(REG_RIRBWP) & 0xFF);
        if (rwp != g_rirbRp) {
            g_rirbRp = (u16)((g_rirbRp + 1) % g_rirbEntries);
            u64 resp = g_rirb[g_rirbRp];                // 8 байт: ответ + расширение
            // ОБЯЗАТЕЛЬНО подтвердить флаг ответа, иначе контроллер перестаёт
            // разбирать CORB и следующая команда просто виснет. Ловилось так:
            // первая команда проходит, вторая - таймаут, CORBRP замер на единице.
            w8(REG_RIRBSTS, 0x05);                      // RINTFL | RIRBOIS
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
    if (!g_corb) {                               // память под кольца берём один раз:
        u64 phys = pmm::allocContiguous(2);      // init может перебрать несколько контроллеров
        if (!phys) return false;
        g_corbPhys = phys;
        g_rirbPhys = phys + 4096;
        g_corb = static_cast<u32*>(pmm::phys2virt(g_corbPhys));
        g_rirb = static_cast<u64*>(pmm::phys2virt(g_rirbPhys));
    }
    memset(g_corb, 0, 4096);
    memset(g_rirb, 0, 4096);

    // Остановить кольца перед перенастройкой.
    w8(REG_CORBCTL, 0);
    w8(REG_RIRBCTL, 0);

    // Размер колец: берём 256 записей, если поддерживается (бит 6 в CORBSIZE).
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

    // Сброс указателя чтения CORB: пишем бит 15 и ждём, пока аппаратура
    // подтвердит, потом снимаем. Некоторые контроллеры без этого не стартуют.
    w16(REG_CORBRP, 0x8000);
    for (int i = 0; i < 1000 && !(r16(REG_CORBRP) & 0x8000); ++i) spin(1);
    w16(REG_CORBRP, 0);
    for (int i = 0; i < 1000 && (r16(REG_CORBRP) & 0x8000); ++i) spin(1);

    w16(REG_CORBWP, 0);
    g_corbWp = 0;
    w16(REG_RIRBWP, 0x8000);            // сброс указателя записи RIRB
    g_rirbRp = 0;
    w16(REG_RINTCNT, 0xFF);   // подтверждаем статус вручную, порог берём с запасом

    w8(REG_RIRBSTS, 0x05);              // сбросить залипшие флаги ответов
    w8(REG_CORBCTL, 0x02);              // DMA run
    w8(REG_RIRBCTL, 0x02);              // DMA run (прерывания не нужны - опрашиваем)
    return true;
}

// ---- Обход графа виджетов ----
struct Widget { u8 nid; u8 type; u8 connCount; u8 conn[16]; };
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
        if (longForm) {
            for (int k = 0; k < 2 && i < n; ++k, ++i) w.conn[w.connCount++] = (u8)((v >> (16 * k)) & 0x7F);
        } else {
            for (int k = 0; k < 4 && i < n; ++k, ++i) w.conn[w.connCount++] = (u8)((v >> (8 * k)) & 0x7F);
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
        readConnections(w);
    }
}

// Поиск пути "пин -> ... -> ЦАП" в глубину. path заполняется от пина к ЦАПу.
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
            // Селектор/микшер нужно переключить на ту ветку, по которой пошли.
            if (w->type == WT_SELECTOR || w->type == WT_MIXER)
                codecCmd(g_codec, nid, VERB_SET_CONN_SEL, (u32)i, nullptr);
            return true;
        }
        plen = save;
    }
    return false;
}

// Насколько пин пригоден как выход: чем больше, тем лучше. 0 - не годится.
int pinScore(int nid) {
    u32 cap = getParam(nid, PARAM_PIN_CAP);
    if (!(cap & 0x10)) return 0;                       // не умеет выводить
    u32 cfg = 0;
    codecCmd(g_codec, nid, VERB_GET_CFG_DEF, 0, &cfg);
    u32 conn = (cfg >> 30) & 0x3;                      // 1 = разъёма физически нет
    if (conn == 1) return 0;
    u32 dev = (cfg >> 20) & 0xF;                       // 0=Line Out, 1=Speaker, 2=HP Out
    if (dev == 1) return 3;
    if (dev == 0) return 2;
    if (dev == 2) return 1;
    return 0;
}

void unmute(int nid) {
    // Ставим усилитель на максимум из того, что заявил виджет, и снимаем mute.
    u32 amp = getParam(nid, PARAM_AMP_OUT);
    u32 steps = (amp >> 8) & 0x7F;
    if (!steps) steps = 0x4A;                          // виджет без усилителя - не страшно
    codecCmd(g_codec, nid, VERB_SET_AMP, 0xB000 | (steps & 0x7F), nullptr);
}

bool setupCodecPath() {
    // Функциональная группа звука.
    u32 sub = getParam(0, PARAM_SUBNODES);
    int fgStart = (int)((sub >> 16) & 0xFF), fgCount = (int)(sub & 0xFF);
    int afg = -1;
    for (int i = 0; i < fgCount; ++i) {
        int nid = fgStart + i;
        if ((getParam(nid, PARAM_FG_TYPE) & 0x7F) == 0x01) { afg = nid; break; }
    }
    if (afg < 0) return false;

    codecCmd(g_codec, afg, VERB_SET_POWER, 0, nullptr);   // D0
    msleep(10);
    enumerateWidgets(afg);

    // Лучший выходной пин, от него - путь до ЦАПа.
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

    // Разбудить и открыть всё по пути.
    for (int i = 0; i < plen; ++i) {
        codecCmd(g_codec, path[i], VERB_SET_POWER, 0, nullptr);
        unmute(path[i]);
    }
    // Пин: включить выход и наушниковый усилитель, поднять EAPD (без него на
    // ноутбуках и части плат динамики остаются глухими).
    codecCmd(g_codec, g_pin, VERB_SET_PIN_CTL, 0x40 | 0x80, nullptr);
    codecCmd(g_codec, g_pin, VERB_SET_EAPD, 0x02, nullptr);
    return true;
}

bool setupStream() {
    // Буфер кольца + таблица дескрипторов (тоже единожды - см. setupRings).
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
        g_bdl[i].flags = 0;                      // прерывания не нужны, читаем LPIB
    }

    // Выходные дескрипторы идут после входных.
    u16 gcap = r16(REG_GCAP);
    u32 iss = (gcap >> 8) & 0xF;
    g_outStream = iss;                            // первый выходной

    // Сброс дескриптора.
    w8(sdReg(SD_CTL), 0x01);
    for (int i = 0; i < 1000 && !(r8(sdReg(SD_CTL)) & 0x01); ++i) spin(1);
    w8(sdReg(SD_CTL), 0x00);
    for (int i = 0; i < 1000 && (r8(sdReg(SD_CTL)) & 0x01); ++i) spin(1);

    w32(sdReg(SD_CBL), RING_BYTES);
    w16(sdReg(SD_LVI), (u16)(BDL_ENTRIES - 1));
    w32(sdReg(SD_BDPL), (u32)(g_bdlPhys & 0xFFFFFFFF));
    w32(sdReg(SD_BDPU), (u32)(g_bdlPhys >> 32));

    // 48 кГц, 16 бит, 2 канала: база 48к (бит14=0), множители 1, BITS=001, CHAN=1.
    constexpr u16 FMT = (1u << 4) | 1u;
    w16(sdReg(SD_FMT), FMT);
    codecCmd(g_codec, g_dac, VERB_SET_FORMAT, FMT, nullptr);

    // Тег потока 1, канал 0. Тег должен совпасть у дескриптора и у ЦАПа.
    constexpr u32 TAG = 1;
    u32 ctl = r32(sdReg(SD_CTL)) & 0x000FFFFF;
    w32(sdReg(SD_CTL), ctl | (TAG << 20));
    codecCmd(g_codec, g_dac, VERB_SET_STREAM, (TAG << 4) | 0, nullptr);

    w8(sdReg(SD_STS), 0x1C);                      // сбросить залипшие флаги
    w8(sdReg(SD_CTL), (u8)(r8(sdReg(SD_CTL)) | 0x02));   // RUN
    g_writePos = 0;
    return true;
}

} // namespace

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
        case 14: {                       // пик амплитуды в кольце - есть ли вообще звук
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
int outputPin() { return g_pin; }
int outputDac() { return g_dac; }
bool ready() { return g_ready; }
const char* name() { return g_name; }

namespace {

// Аудиоконтроллер видеокарты (NVIDIA / AMD-ATI / Intel DG) выводит только в HDMI/DP:
// аналоговых пинов у его кодека нет, колонки туда не воткнуть. Такие пробуем
// последними - иначе на машине с дискретной видеокартой драйвер цепляется за неё
// (она обычно раньше по номеру шины) и звука нет вовсе.
bool isGpuAudio(const pci::Device& d) {
    return d.vendor == 0x10DE || d.vendor == 0x1002;
}

// Все найденные контроллеры класса 04:03 - между ними можно переключаться.
constexpr int MAX_DEV = 8;
pci::Device g_devs[MAX_DEV];
char g_devName[MAX_DEV][40];
int  g_ndevs = 0;
int  g_cur = -1;

// Человекочитаемое имя контроллера.
char g_nameBuf[40];
const char* describeInto(char* g_nameBuf, const pci::Device& d) {
    const char* mk = "HD Audio";
    switch (d.vendor) {
        case 0x8086: mk = "Intel HDA";  break;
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

// Попытка поднять ОДИН контроллер целиком. false - этот не годится, пробуем следующий.
bool bringUp(const pci::Device& dev) {
    g_mmio = nullptr; g_ready = false;
    g_codec = -1; g_dac = -1; g_pin = -1; g_vendor = 0; g_nwid = 0;

    u64 base = pci::bar(dev, 0);
    if (!base) { g_name = "нет BAR"; return false; }
    pci::enableBusMaster(dev);
    g_mmio = static_cast<volatile u8*>(vmm::mapMmio(base, 0x4000));
    if (!g_mmio) { g_name = "нет MMIO"; return false; }

    // Сброс контроллера: снять CRST, дождаться нуля, поднять и дождаться единицы.
    w32(REG_GCTL, r32(REG_GCTL) & ~1u);
    for (int i = 0; i < 1000 && (r32(REG_GCTL) & 1); ++i) spin(1);
    w32(REG_GCTL, r32(REG_GCTL) | 1u);
    for (int i = 0; i < 1000 && !(r32(REG_GCTL) & 1); ++i) spin(1);
    if (!(r32(REG_GCTL) & 1)) { g_name = "не сбрасывается"; return false; }
    spin(600);                                     // кодекам нужно ~521 мкс на объявление

    u16 states = r16(REG_STATESTS);
    if (!states) { g_name = "нет кодеков"; return false; }
    w32(REG_INTCTL, 0);                            // работаем опросом, прерывания не нужны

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

} // namespace

bool init() {
    // Контроллеров класса 04:03 в машине бывает несколько (встроенный звук платы
    // плюс по одному на каждую видеокарту). Берём первый, который реально доводит
    // сигнал до аналогового выхода, а не первый по порядку на шине. Остальные
    // остаются в списке - их можно выбрать руками в настройках.
    g_ndevs = pci::findAll(0x04, 0x03, 0xFF, g_devs, MAX_DEV);
    if (g_ndevs == 0) { g_name = "не найдена"; return false; }
    for (int i = 0; i < g_ndevs; ++i) describeInto(g_devName[i], g_devs[i]);

    for (int pass = 0; pass < 2; ++pass)             // сначала не-GPU, потом HDMI-звук
        for (int i = 0; i < g_ndevs; ++i)
            if (isGpuAudio(g_devs[i]) == (pass == 1) && bringUp(g_devs[i])) {
                g_cur = i;
                return true;
            }

    g_mmio = nullptr;                                // ни один не подошёл
    return false;
}

int deviceCount() { return g_ndevs; }
int currentDevice() { return g_cur; }
const char* deviceName(int i) {
    return (i >= 0 && i < g_ndevs) ? g_devName[i] : "";
}
bool deviceIsGpu(int i) { return (i >= 0 && i < g_ndevs) && isGpuAudio(g_devs[i]); }

// Переключиться на другой контроллер. Поток звука сначала останавливаем флагом
// g_ready и ждём пару миллисекунд: он крутится параллельно и пишет в кольцо по
// g_mmio, а тот сейчас сменится.
bool select(int i) {
    if (i < 0 || i >= g_ndevs) return false;
    if (i == g_cur && g_ready) return true;

    bool wasReady = g_ready;
    g_ready = false;
    msleep(5);                                       // дать потоку заметить остановку
    if (wasReady && g_mmio) w8(sdReg(SD_CTL), (u8)(r8(sdReg(SD_CTL)) & ~0x02u));   // снять RUN

    if (bringUp(g_devs[i])) { g_cur = i; return true; }

    // Не завелось - вернуться на прежний, чтобы не остаться совсем без звука.
    if (g_cur >= 0 && g_cur != i && bringUp(g_devs[g_cur])) return false;
    g_cur = -1;
    return false;
}

// Один проход доливки кольца. Отдельно от thread() он нужен панике ядра: там
// уже нет ни прерываний, ни планировщика, а звук ошибки доиграть надо.
void pump() {
    if (!g_ready) return;
    u32 play = r32(sdReg(SD_LPIB)) % RING_BYTES;
    u32 target = (play + RING_BYTES / 2) % RING_BYTES;
    u32 avail = (target + RING_BYTES - g_writePos) % RING_BYTES;
    if (avail < BYTES_PER_FRAME) return;
    u32 chunk = avail;
    if (g_writePos + chunk > RING_BYTES) chunk = RING_BYTES - g_writePos;
    u32 frames = chunk / BYTES_PER_FRAME;
    if (!frames) return;
    audio::mix(reinterpret_cast<i16*>(g_ring + g_writePos), frames);
    ++g_fills;
    g_writePos = (g_writePos + frames * BYTES_PER_FRAME) % RING_BYTES;
}

// Держим кольцо заполненным. Ориентир - LPIB: позиция, до которой контроллер
// уже дочитал. Пишем всё, что между нашим курсором и "позицией чтения минус
// небольшой запас", чтобы не наступить DMA на пятки.
[[noreturn]] void thread() {
    for (;;) {
        asm volatile("hlt");
        pump();
    }
}

} // namespace yvak::hda
