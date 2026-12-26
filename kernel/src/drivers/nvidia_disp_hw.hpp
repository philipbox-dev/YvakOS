// ЫвакОС - команды дисплея NVIDIA: методы core и окон, тайминги, таблица объектов RAMHT
// и единичные LUT. Только байты, карта здесь не нужна. Смещения взяты из заголовков
// классов c57d и c57e в nouveau: на Ada core это c77d, окно c67e, а методы те же.
#pragma once
#include "../types.h"

namespace yvak::nvidia {
constexpr yvak::u32 DISP_ROOT_CLASS = 0xC770, DISP_CORE_CLASS = 0xC77D, DISP_WNDW_CLASS = 0xC67E;
constexpr yvak::u32 CTX_SYNC = 0xF0000000u, CTX_VRAM = 0xF0000001u, CTX_FB = 0xFB000000u;
constexpr yvak::u32 PIXEL_A8R8G8B8 = 0xCF;
constexpr yvak::u32 LUT_ENTRIES = 1024, LUT_HEADER = 0x20, LUT_ENTRY = 8;
constexpr yvak::u32 LUT_BYTES = LUT_HEADER + (LUT_ENTRIES + 1) * LUT_ENTRY;
constexpr yvak::u32 RAMHT_BYTES = 0x2000, RAMHT_BITS = 10, DISP_OBJECT_SIZE = 0x20;
// Объектов два у core и по три у четырёх окон. Запас важен: при месте на 8 штук девятый
// молча ронял запуск второго монитора.
constexpr yvak::u32 DISP_MAX_OBJECTS = 32, DISP_IMAGE_BYTES = RAMHT_BYTES + DISP_MAX_OBJECTS * DISP_OBJECT_SIZE;
// У кадра nouveau тоже просит большие страницы, поэтому флаги те же, что у остальных.
constexpr yvak::u32 CTXDMA_FLAGS_SYNC = 0x45, CTXDMA_FLAGS_FB = 0x45;
constexpr yvak::u32 MAX_TMDS_HZ = 340000000;

struct DisplayTiming {
    bool valid = false, hsyncNegative = false, vsyncNegative = false;
    yvak::u32 hz = 0, width = 0, height = 0;
    yvak::u32 hBlank = 0, hFront = 0, hSync = 0, vBlank = 0, vFront = 0, vSync = 0;
};

// Одна головка целиком: для уже зажжённой это значения, снятые с неё самой.
struct HeadSetup {
    yvak::u32 head = 0, displayId = 0;
    yvak::u32 rasterSize = 0, syncEnd = 0, blankEnd = 0, blankStart = 0, blank2 = 1, interlace = 0;
    yvak::u32 hz = 0, hzMax = 0, resource = 0, viewIn = 0, viewOut = 0, procamp = 0, dither = 0;
    yvak::u64 olut = 0;
};

struct WindowSetup {
    yvak::u32 windowMask = 0, width = 0, height = 0, pitch = 0, outWidth = 0, outHeight = 0;
    yvak::u64 offset = 0, ilut = 0;
    yvak::u32 depth = 255;      // чем меньше, тем ближе к зрителю
    yvak::u32 pixelWidth = 0;   // источник, если он не равен размеру на экране
    yvak::u32 pixelHeight = 0;
};

// Описатель режима EDID: 18 байт. Нули в первых двух байтах значат "не режим".
inline DisplayTiming parseEdidTiming(const yvak::u8* b) {
    constexpr yvak::u32 HZ_UNIT = 10000, DIGITAL_SEPARATE = 3;
    DisplayTiming t;
    yvak::u32 clock = b[0] | ((yvak::u32)b[1] << 8);
    if (!clock) return t;
    t.hz = clock * HZ_UNIT;
    t.width = b[2] | ((yvak::u32)(b[4] & 0xF0) << 4);
    t.hBlank = b[3] | ((yvak::u32)(b[4] & 0x0F) << 8);
    t.height = b[5] | ((yvak::u32)(b[7] & 0xF0) << 4);
    t.vBlank = b[6] | ((yvak::u32)(b[7] & 0x0F) << 8);
    t.hFront = b[8] | ((yvak::u32)(b[11] & 0xC0) << 2);
    t.hSync = b[9] | ((yvak::u32)(b[11] & 0x30) << 4);
    t.vFront = (b[10] >> 4) | ((yvak::u32)(b[11] & 0x0C) << 2);
    t.vSync = (b[10] & 0x0F) | ((yvak::u32)(b[11] & 0x03) << 4);
    if (((b[17] >> 3) & 3) == DIGITAL_SEPARATE) {
        t.vsyncNegative = !(b[17] & 4);
        t.hsyncNegative = !(b[17] & 2);
    }
    t.valid = t.width && t.height && t.hBlank > t.hFront && t.vBlank > t.vFront;
    return t;
}

// Если монитор предлагает только режимы быстрее HDMI 1.4, считаю сокращённую развёртку
// CVT на 60 Гц: 2560x1440 укладывается в 242 МГц.
inline DisplayTiming reducedTiming60(yvak::u32 width, yvak::u32 height) {
    constexpr yvak::u32 H_BLANK = 160, H_FRONT = 48, H_SYNC = 32, V_FRONT = 3, V_SYNC = 5, HZ = 60;
    constexpr yvak::u32 MIN_BLANK_PER_MILLE = 972;
    DisplayTiming t;
    yvak::u32 total = (height * 1000 + MIN_BLANK_PER_MILLE - 1) / MIN_BLANK_PER_MILLE;
    t.width = width;
    t.height = height;
    t.hBlank = H_BLANK;
    t.hFront = H_FRONT;
    t.hSync = H_SYNC;
    t.vBlank = total - height;
    t.vFront = V_FRONT;
    t.vSync = V_SYNC;
    t.vsyncNegative = true;
    t.hz = (width + H_BLANK) * total * HZ;
    t.valid = width && height && t.vBlank > V_FRONT;
    return t;
}

// Сколько точек в секунду пропускает линия DP при 24 битах на точку. bw - код скорости
// DPCD (0x06, 0x0a, 0x14, 0x1e): после 8b/10b каждая линия несёт bw * 27 МБ/с.
inline yvak::u32 dpMaxPixelHz(yvak::u32 lanes, yvak::u32 bw) {
    constexpr yvak::u64 BYTES_PER_UNIT = 27000000, BYTES_PER_PIXEL = 3;
    return (yvak::u32)((yvak::u64)lanes * bw * BYTES_PER_UNIT / BYTES_PER_PIXEL);
}

// Самый быстрый режим базового блока, который пролезет в maxHz. По умолчанию это
// TMDS без скремблирования (HDMI 1.4); у DP предел даёт линия, см. dpMaxPixelHz.
inline DisplayTiming pickTiming(const yvak::u8* edid, yvak::u32 maxHz = MAX_TMDS_HZ) {
    constexpr yvak::u32 FIRST = 54, SIZE = 18, COUNT = 4;
    DisplayTiming best, top;
    for (yvak::u32 k = 0; k < COUNT; ++k) {
        DisplayTiming t = parseEdidTiming(edid + FIRST + k * SIZE);
        if (!t.valid) continue;
        if (!top.valid) top = t;
        if (t.hz <= maxHz && t.hz > best.hz) best = t;
    }
    if (best.valid || !top.valid) return best;
    DisplayTiming reduced = reducedTiming60(top.width, top.height);
    return reduced.hz <= maxHz ? reduced : DisplayTiming{};
}

// Почему выход не годится во второй монитор, nullptr - годится.
inline const char* darkProblem(bool connected, int head, bool edidRead, bool timingValid) {
    if (!connected) return "не подключён";
    if (head >= 0) return "уже светится (головка занята)";
    if (!edidRead) return "EDID не прочитан, монитор не ответил";
    if (!timingValid) return "в EDID нет режима, который пролезет в выход";
    return nullptr;
}

inline yvak::u32 packPair(yvak::u32 x, yvak::u32 y) { return (x & 0xFFFF) | (y << 16); }

// Железо считает строку от начала синхроимпульса, поэтому всё со сдвигом и минус один.
inline HeadSetup headFromTiming(yvak::u32 head, yvak::u32 displayId, const DisplayTiming& t) {
    constexpr yvak::u32 DEPTH_24 = 4u << 4, HSYNC_NEGATIVE = 1u << 2, VSYNC_NEGATIVE = 1u << 3, NO_PACKET_WINDOW = 0x3Fu << 26;
    HeadSetup h;
    h.head = head;
    h.displayId = displayId;
    yvak::u32 hBlankEnd = t.hBlank - t.hFront - 1, vBlankEnd = t.vBlank - t.vFront - 1;
    h.rasterSize = packPair(t.width + t.hBlank, t.height + t.vBlank);
    h.syncEnd = packPair(t.hSync - 1, t.vSync - 1);
    h.blankEnd = packPair(hBlankEnd, vBlankEnd);
    h.blankStart = packPair(hBlankEnd + t.width, vBlankEnd + t.height);
    h.hz = h.hzMax = t.hz;
    h.resource = DEPTH_24 | NO_PACKET_WINDOW | (t.hsyncNegative ? HSYNC_NEGATIVE : 0) | (t.vsyncNegative ? VSYNC_NEGATIVE : 0);
    h.viewIn = h.viewOut = packPair(t.width, t.height);
    return h;
}

struct DispPush {
    yvak::u32* data = nullptr;
    yvak::u32 cap = 0, count = 0;
    bool overflow = false;
};

// Заголовок метода: число слов с бита 18 и смещение метода как есть.
inline void pushMethod(DispPush& p, yvak::u32 method, yvak::u32 value) {
    if (p.count + 2 > p.cap) { p.overflow = true; return; }
    p.data[p.count++] = (1u << 18) | method;
    p.data[p.count++] = value;
}

inline void pushCoreInit(DispPush& p) {
    constexpr yvak::u32 WINDOWS = 8, STEP = 0x80, FORMATS = 0xF;
    constexpr yvak::u32 USAGE = 0x7FFF | (1u << 16) | (1u << 20);
    pushMethod(p, 0x208, CTX_SYNC);
    for (yvak::u32 w = 0; w < WINDOWS; ++w) {
        pushMethod(p, 0x1004 + w * STEP, FORMATS);
        pushMethod(p, 0x1008 + w * STEP, 0);
        pushMethod(p, 0x1010 + w * STEP, USAGE);
    }
}

inline void pushWindowOwners(DispPush& p) {
    constexpr yvak::u32 WINDOWS = 8, STEP = 0x80;
    for (yvak::u32 w = 0; w < WINDOWS; ++w) pushMethod(p, 0x1000 + w * STEP, w >> 1);
}

constexpr yvak::u32 HEAD_STEP = 0x400;

// Первое обновление: режим без LUT. GOP оставляет окна в своём формате, и выходной LUT в
// одном обновлении с ними карта считает разнобоем. У nouveau то же самое, с комментарием.
inline void pushHead(DispPush& p, const HeadSetup& h) {
    constexpr yvak::u32 USAGE = 4 | (1u << 4) | (1u << 8) | (1u << 12);
    constexpr yvak::u32 SCALER_TWO_TAPS = 1 | (1u << 4);
    yvak::u32 o = h.head * HEAD_STEP;
    pushMethod(p, 0x204C + o, h.viewIn);
    pushMethod(p, 0x2058 + o, h.viewOut);
    pushMethod(p, 0x2064 + o, h.rasterSize);
    pushMethod(p, 0x2068 + o, h.syncEnd);
    pushMethod(p, 0x206C + o, h.blankEnd);
    pushMethod(p, 0x2070 + o, h.blankStart);
    pushMethod(p, 0x2074 + o, h.blank2);
    pushMethod(p, 0x2008 + o, h.interlace);
    pushMethod(p, 0x200C + o, h.hz);
    pushMethod(p, 0x2028 + o, h.hzMax);
    pushMethod(p, 0x2030 + o, USAGE);
    pushMethod(p, 0x2014 + o, SCALER_TWO_TAPS);
    pushMethod(p, 0x2018 + o, h.dither);
    pushMethod(p, 0x2000 + o, h.procamp);
    pushMethod(p, 0x2004 + o, h.resource);
    pushMethod(p, 0x2020 + o, h.displayId);
}

inline void pushHeadLut(DispPush& p, const HeadSetup& h) {
    constexpr yvak::u32 OLUT_CONTROL = 1 | (2u << 2) | ((4 + LUT_ENTRIES + 1) << 8);
    yvak::u32 o = h.head * HEAD_STEP;
    pushMethod(p, 0x2280 + o, OLUT_CONTROL);
    pushMethod(p, 0x2284 + o, 0xFFFFFFFFu);
    pushMethod(p, 0x2288 + o, CTX_VRAM);
    pushMethod(p, 0x228C + o, (yvak::u32)(h.olut >> 8));
}

inline void pushSorControl(DispPush& p, yvak::u32 sor, yvak::u32 value) { pushMethod(p, 0x300 + sor * 0x20, value); }

inline void pushCoreUpdate(DispPush& p, yvak::u32 windows, yvak::u32 notifyOffset, yvak::u32 cursors = 0) {
    constexpr yvak::u32 NOTIFY_ON = 1u << 12;
    pushMethod(p, 0x20C, notifyOffset | NOTIFY_ON);
    pushMethod(p, 0x218, cursors);
    pushMethod(p, 0x21C, windows);
    pushMethod(p, 0x200, 1);
    pushMethod(p, 0x20C, 0);
}

inline void pushWindow(DispPush& p, const WindowSetup& w) {
    constexpr yvak::u32 PITCH_SHIFT = 6, ILUT_CONTROL = (2u << 2) | ((4 + LUT_ENTRIES + 1) << 8);
    constexpr yvak::u32 UNITY = 0x10000, DEPTH_SHIFT = 4, ALPHA_ONE = 255;
    constexpr yvak::u32 BLEND = 2 | (2u << 4) | (4u << 8) | (4u << 12), KEY_ALL = 0xFFFF0000u;
    constexpr yvak::u32 STORAGE_ONE_GOB = 0;
    pushMethod(p, 0x308, 1);
    pushMethod(p, 0x224, packPair(w.pixelWidth ? w.pixelWidth : w.width, w.pixelHeight ? w.pixelHeight : w.height));
    // У C67E поля раскладки нет, линейность задаёт контекст: бит 0x100000 в нём не стоит.
    // Бит 4 отсюда из заголовка C57E, на карте он дал INVALID_ARG 0x800000 на этом методе.
    pushMethod(p, 0x228, STORAGE_ONE_GOB);
    pushMethod(p, 0x22C, PIXEL_A8R8G8B8);
    pushMethod(p, 0x230, w.pitch >> PITCH_SHIFT);
    // В nouveau тут PUSH_MTHD(..., handle, 1), и единица это длина массива, а не второй
    // слот. Я записал её методом 0x244, карта ответила UNRESOLVABLE_HANDLE и встала.
    pushMethod(p, 0x240, CTX_FB);
    pushMethod(p, 0x260, (yvak::u32)(w.offset >> 8));
    pushMethod(p, 0x290, 0);
    pushMethod(p, 0x298, packPair(w.pixelWidth ? w.pixelWidth : w.width, w.pixelHeight ? w.pixelHeight : w.height));
    pushMethod(p, 0x2A4, packPair(w.outWidth, w.outHeight));
    pushMethod(p, 0x440, ILUT_CONTROL);
    pushMethod(p, 0x444, CTX_VRAM);
    pushMethod(p, 0x448, (yvak::u32)(w.ilut >> 8));
    for (yvak::u32 i = 0; i < 12; ++i) pushMethod(p, 0x400 + i * 4, i % 5 ? 0 : UNITY);
    pushMethod(p, 0x2EC, w.depth << DEPTH_SHIFT);
    pushMethod(p, 0x2F0, ALPHA_ONE);
    pushMethod(p, 0x2F4, BLEND);
    for (yvak::u32 key = 0x2F8; key <= 0x304; key += 4) pushMethod(p, key, KEY_ALL);
    pushMethod(p, 0x370, 1);
    pushMethod(p, 0x374, w.windowMask);
    pushMethod(p, 0x200, 1);
}

// Переворот на vblank: только адрес кадра и уведомление, остальное окно уже знает.
inline void pushFlip(DispPush& p, yvak::u64 offset, yvak::u32 notifyOffset) {
    constexpr yvak::u32 MIN_INTERVAL_ONE = 1;
    pushMethod(p, 0x308, MIN_INTERVAL_ONE);
    pushMethod(p, 0x21C, CTX_SYNC);
    pushMethod(p, 0x220, notifyOffset);
    pushMethod(p, 0x260, (yvak::u32)(offset >> 8));
    pushMethod(p, 0x370, 0);
    pushMethod(p, 0x374, 0);
    pushMethod(p, 0x200, 1);
}

inline void pushCursor(DispPush& p, yvak::u32 head, yvak::u64 offset) {
    constexpr yvak::u32 ENABLE = 1u << 31, SIZE_128 = 2u << 8, K1 = 0xFF, CURSOR_K1 = 2u << 8, VIEWPORT_NEG_K1_SRC = 7u << 12;
    yvak::u32 o = head * HEAD_STEP;
    pushMethod(p, 0x209C + o, ENABLE | PIXEL_A8R8G8B8 | SIZE_128);
    pushMethod(p, 0x20A0 + o, K1 | CURSOR_K1 | VIEWPORT_NEG_K1_SRC);
    pushMethod(p, 0x2088 + o, CTX_VRAM);
    pushMethod(p, 0x2090 + o, (yvak::u32)(offset >> 8));
}

// Плоскость уже настроена: новый кадр, размер и позиция на vblank.
inline void pushPlaneFrame(DispPush& p, const WindowSetup& w, yvak::u32 notifyOffset) {
    constexpr yvak::u32 PITCH_SHIFT = 6;
    pushMethod(p, 0x224, packPair(w.pixelWidth, w.pixelHeight));
    pushMethod(p, 0x230, w.pitch >> PITCH_SHIFT);
    pushMethod(p, 0x240, CTX_FB);
    pushMethod(p, 0x298, packPair(w.pixelWidth, w.pixelHeight));
    pushMethod(p, 0x2A4, packPair(w.outWidth, w.outHeight));
    pushFlip(p, w.offset, notifyOffset);
}

inline void pushPlaneOff(DispPush& p) {
    pushMethod(p, 0x308, 0);
    pushMethod(p, 0x240, 0);
    pushMethod(p, 0x370, 0);
    pushMethod(p, 0x374, 0);
    pushMethod(p, 0x200, 1);
}

inline yvak::u32 ramhtHash(yvak::u32 chid, yvak::u32 handle) {
    yvak::u32 hash = 0;
    for (; handle; handle >>= RAMHT_BITS) hash ^= handle & ((1u << RAMHT_BITS) - 1);
    return hash ^ (chid << (RAMHT_BITS - 4));
}

// image это начало памяти дисплея: сначала таблица, за ней сами описатели.
struct DispImage {
    yvak::u32* words = nullptr;
    yvak::u32 next = RAMHT_BYTES, client = 0;
};

inline bool dispAddObject(DispImage& d, yvak::u32 chid, yvak::u32 handle, yvak::u32 flags, yvak::u64 start, yvak::u64 limit) {
    constexpr yvak::u32 ENTRIES = RAMHT_BYTES / 8, CHID_SHIFT = 25, OFFSET_SHIFT = 9, CLIENT_MASK = 0x3FFF;
    if (d.next + DISP_OBJECT_SIZE > DISP_IMAGE_BYTES) return false;
    yvak::u32 slot = ramhtHash(chid, handle) & (ENTRIES - 1);
    for (yvak::u32 tries = 0; d.words[slot * 2] && tries < ENTRIES; ++tries) slot = (slot + 1) & (ENTRIES - 1);
    if (d.words[slot * 2]) return false;
    yvak::u32 at = d.next / 4;
    d.words[at] = flags;
    d.words[at + 1] = (yvak::u32)(start >> 8);
    d.words[at + 2] = (yvak::u32)(start >> 40);
    d.words[at + 3] = (yvak::u32)(limit >> 8);
    d.words[at + 4] = (yvak::u32)(limit >> 40);
    d.words[slot * 2] = handle;
    d.words[slot * 2 + 1] = (chid << CHID_SHIFT) | (d.client & CLIENT_MASK) | (d.next << OFFSET_SHIFT);
    d.next += DISP_OBJECT_SIZE;
    return true;
}

inline yvak::u16 lutValue(yvak::u32 i) { return (yvak::u16)(i * 0xFFFF / (LUT_ENTRIES - 1)); }

// Входной LUT на Tu10x и новее хранит 16-битные числа с плавающей точкой.
inline yvak::u16 fixedToFloat16(yvak::u16 fixed) {
    constexpr int BIAS = 15, MANTISSA_SHIFT = 6;
    if (!fixed) return 0;
    int exponent = 0;
    while (--exponent && !(fixed & 0x8000)) fixed = (yvak::u16)(fixed << 1);
    yvak::u32 mantissa = (((yvak::u32)fixed << 1) & 0xFFC0) >> MANTISSA_SHIFT;
    return (yvak::u16)(((exponent + BIAS) << 10) | mantissa);
}

// Единичная таблица: nouveau на этих картах всегда её ставит, даже без гаммы.
inline void fillLut(yvak::u16* out, bool floating) {
    yvak::u32 at = LUT_HEADER / 2;
    for (yvak::u32 i = 0; i < LUT_HEADER / 2; ++i) out[i] = 0;
    for (yvak::u32 i = 0; i <= LUT_ENTRIES; ++i) {
        yvak::u16 fixed = lutValue(i < LUT_ENTRIES ? i : LUT_ENTRIES - 1);
        yvak::u16 v = floating ? fixedToFloat16(fixed) : fixed;
        out[at++] = v;
        out[at++] = v;
        out[at++] = v;
        out[at++] = 0;
    }
}
}
