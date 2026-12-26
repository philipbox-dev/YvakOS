// ЫвакОС - подготовка к запуску GSP: где что лежит в видеопамяти, таблицы страниц образа
// и описание WPR. Всё считается заранее и без карты: числа и формулы взяты из nova для
// прошивки 570.144 и проверяются тестом на значениях настоящей RTX 4060.
#pragma once
#include "../types.h"

namespace yvak::nvidia {
constexpr yvak::u64 GSP_PAGE = 4096;
constexpr yvak::u32 WPR_META_SIZE = 256;

struct FbRange {
    yvak::u64 start = 0, end = 0;
    yvak::u64 size() const { return end - start; }
};

struct FbLayout {
    yvak::u64 fbSize = 0;
    FbRange vga, frts, boot, elf, wprHeap, wpr2, nonWprHeap;
    yvak::u64 wprEnd = 0;
};

namespace gsp_detail {
constexpr yvak::u64 MB = 1ull << 20, GB = 1ull << 30;
constexpr yvak::u64 alignDown(yvak::u64 v, yvak::u64 a) { return v & ~(a - 1); }
constexpr yvak::u64 alignUp(yvak::u64 v, yvak::u64 a) { return (v + a - 1) & ~(a - 1); }
}

// Куча GSP на GA102 и новее: ядро libos, рабочая память RM, один клиент и служебное
// место на каждый гигабайт видеопамяти.
inline yvak::u64 wprHeapSize(yvak::u64 fbSize) {
    using namespace gsp_detail;
    constexpr yvak::u64 OS_SIZE = 23068672, BASE_RM = 8388608, CLIENT = 100663296, PER_GB = 98304;
    constexpr yvak::u64 MIN_SIZE = 88 * MB, MAX_SIZE = 280 * MB;
    yvak::u64 gigabytes = (fbSize + GB - 1) / GB;
    yvak::u64 size = OS_SIZE + BASE_RM + alignUp(CLIENT, MB) + alignUp(PER_GB * gigabytes, MB);
    if (size < MIN_SIZE) return MIN_SIZE;
    if (size > MAX_SIZE - 1) return MAX_SIZE - 1;
    return size;
}

// Раскладка идёт сверху вниз. FRTS обязана совпасть с той, что просили у FWSEC.
inline FbLayout computeFbLayout(yvak::u64 fbSize, yvak::u64 vgaBase, yvak::u64 bootloaderSize, yvak::u64 firmwareSize) {
    using namespace gsp_detail;
    constexpr yvak::u64 FRTS_ALIGN = 128ull << 10, FRTS_SIZE = MB, ELF_ALIGN = 64ull << 10;
    constexpr yvak::u64 NON_WPR_HEAP = MB;
    FbLayout l;
    l.fbSize = fbSize;
    l.vga = { vgaBase, fbSize };
    l.wprEnd = alignDown(vgaBase, FRTS_ALIGN);
    l.frts.start = l.wprEnd - FRTS_SIZE;
    l.frts.end = l.frts.start + FRTS_SIZE;
    l.boot.start = alignDown(l.frts.start - bootloaderSize, GSP_PAGE);
    l.boot.end = l.boot.start + bootloaderSize;
    l.elf.start = alignDown(l.boot.start - firmwareSize, ELF_ALIGN);
    l.elf.end = l.elf.start + firmwareSize;
    l.wprHeap.start = alignDown(l.elf.start - wprHeapSize(fbSize), MB);
    l.wprHeap.end = alignDown(l.elf.start, MB);
    l.wpr2.start = alignDown(l.wprHeap.start - WPR_META_SIZE, MB);
    l.wpr2.end = l.frts.end;
    l.nonWprHeap = { l.wpr2.start - NON_WPR_HEAP, l.wpr2.start };
    return l;
}

struct Radix3Sizes {
    yvak::u64 dataPages = 0, level2Pages = 0, level1Pages = 0;
};

// Образ GSP описан деревом из трёх уровней: GSP видит память только через него.
inline Radix3Sizes radix3Sizes(yvak::u64 firmwareSize) {
    constexpr yvak::u64 ENTRIES = GSP_PAGE / sizeof(yvak::u64);
    Radix3Sizes s;
    s.dataPages = (firmwareSize + GSP_PAGE - 1) / GSP_PAGE;
    s.level2Pages = (s.dataPages + ENTRIES - 1) / ENTRIES;
    s.level1Pages = (s.level2Pages + ENTRIES - 1) / ENTRIES;
    return s;
}

// Страницы лежат подряд, поэтому каждый уровень это просто счётчик адресов.
inline void fillPageList(yvak::u64* table, yvak::u64 pages, yvak::u64 firstPhys) {
    for (yvak::u64 i = 0; i < pages; ++i) table[i] = firstPhys + i * GSP_PAGE;
}

struct WprMetaParams {
    yvak::u64 radix3Phys = 0, firmwareSize = 0;
    yvak::u64 bootloaderPhys = 0, bootloaderSize = 0;
    yvak::u64 codeOffset = 0, dataOffset = 0, manifestOffset = 0;
    yvak::u64 signaturePhys = 0, signatureSize = 0;
};

inline void buildWprMeta(yvak::u8* out, const WprMetaParams& p, const FbLayout& l) {
    constexpr yvak::u64 MAGIC = 0xDC3AAE21371A60B3ull, REVISION = 1;
    auto put = [out](int at, yvak::u64 v) { for (int i = 0; i < 8; ++i) out[at + i] = (yvak::u8)(v >> (i * 8)); };
    for (yvak::u32 i = 0; i < WPR_META_SIZE; ++i) out[i] = 0;
    put(0, MAGIC);
    put(8, REVISION);
    put(16, p.radix3Phys);
    put(24, p.firmwareSize);
    put(32, p.bootloaderPhys);
    put(40, p.bootloaderSize);
    put(48, p.codeOffset);
    put(56, p.dataOffset);
    put(64, p.manifestOffset);
    put(72, p.signaturePhys);
    put(80, p.signatureSize);
    put(88, l.nonWprHeap.start);
    put(96, l.nonWprHeap.start);
    put(104, l.nonWprHeap.size());
    put(112, l.wpr2.start);
    put(120, l.wprHeap.start);
    put(128, l.wprHeap.size());
    put(136, l.elf.start);
    put(144, l.boot.start);
    put(152, l.frts.start);
    put(160, l.frts.size());
    put(168, l.wprEnd);
    put(176, l.fbSize);
    put(184, l.vga.start);
    put(192, l.vga.size());
}
}
