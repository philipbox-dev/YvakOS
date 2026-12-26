// ЫвакОС - разбор файлов прошивки GSP версии 570.144: booter, bootloader и образ GSP.
// Только байты, карта здесь не нужна: всё проверяется тестом и на настоящих файлах.
// Сами файлы лежат на разделе данных, в образ и в репозиторий они не попадают.
#pragma once
#include "../types.h"

namespace yvak::nvidia {
struct BinInfo {
    bool ok = false;
    yvak::u32 headerOffset = 0, dataOffset = 0, dataSize = 0;
};

struct BooterInfo {
    const char* problem = nullptr;
    yvak::u32 dataOffset = 0, dataSize = 0;
    yvak::u32 patchLocation = 0, pkcDataOffset = 0;
    yvak::u32 signatureOffset = 0, signatureSize = 0, signatureCount = 0;
    yvak::u32 fuseVersion = 0, engineMask = 0, ucodeId = 0;
    yvak::u32 imemOffset = 0, imemSize = 0, dmemOffset = 0, dmemSize = 0;
};

struct RiscvInfo {
    const char* problem = nullptr;
    yvak::u32 appVersion = 0, dataOffset = 0, dataSize = 0;
    yvak::u32 manifestOffset = 0, manifestSize = 0;
    yvak::u32 monitorCodeOffset = 0, monitorCodeSize = 0, monitorDataOffset = 0, monitorDataSize = 0;
};

struct ElfSection {
    bool found = false;
    yvak::u64 offset = 0, size = 0;
};

namespace fw_detail {
inline yvak::u32 rd32(const yvak::u8* p) {
    return (yvak::u32)p[0] | ((yvak::u32)p[1] << 8) | ((yvak::u32)p[2] << 16) | ((yvak::u32)p[3] << 24);
}
inline yvak::u64 rd64(const yvak::u8* p) { return rd32(p) | ((yvak::u64)rd32(p + 4) << 32); }
inline yvak::u32 rd16(const yvak::u8* p) { return (yvak::u32)p[0] | ((yvak::u32)p[1] << 8); }
inline bool fits(yvak::u64 len, yvak::u64 off, yvak::u64 size) { return off <= len && size <= len - off; }
}

inline BinInfo parseBin(const yvak::u8* d, yvak::u64 len) {
    using namespace fw_detail;
    constexpr yvak::u32 BIN_MAGIC = 0x10DE, BIN_HEADER = 24;
    BinInfo b;
    if (!fits(len, 0, BIN_HEADER) || rd32(d) != BIN_MAGIC) return b;
    b.headerOffset = rd32(d + 12);
    b.dataOffset = rd32(d + 16);
    b.dataSize = rd32(d + 20);
    b.ok = fits(len, b.dataOffset, b.dataSize);
    return b;
}

// Booter запускается на SEC2 и подписан, как FWSEC, но описан другими заголовками.
inline BooterInfo parseBooter(const yvak::u8* d, yvak::u64 len) {
    using namespace fw_detail;
    constexpr yvak::u32 HS_HEADER = 36, META = 12, LOAD_HEADER = 20, APP = 8;
    BooterInfo o;
    BinInfo b = parseBin(d, len);
    if (!b.ok) { o.problem = "нет заголовка файла"; return o; }
    if (!fits(len, b.headerOffset, HS_HEADER)) { o.problem = "нет заголовка HS"; return o; }
    const yvak::u8* h = d + b.headerOffset;
    yvak::u32 patchAt = rd32(h + 8), patchSigAt = rd32(h + 12), metaAt = rd32(h + 16);
    yvak::u32 numSigAt = rd32(h + 24), loadAt = rd32(h + 28);
    if (!fits(len, patchAt, 4) || !fits(len, patchSigAt, 4) || !fits(len, metaAt, META) ||
        !fits(len, numSigAt, 4) || !fits(len, loadAt, LOAD_HEADER + APP)) {
        o.problem = "заголовок HS указывает мимо файла";
        return o;
    }
    o.dataOffset = b.dataOffset;
    o.dataSize = b.dataSize;
    o.patchLocation = rd32(d + patchAt);
    o.signatureCount = rd32(d + numSigAt);
    if (!o.signatureCount) { o.problem = "файл без подписей"; return o; }
    o.signatureSize = rd32(h + 4) / o.signatureCount;
    o.signatureOffset = rd32(h) + rd32(d + patchSigAt);
    if (!fits(len, o.signatureOffset, rd32(h + 4))) { o.problem = "подписи за концом файла"; return o; }
    o.fuseVersion = rd32(d + metaAt);
    o.engineMask = rd32(d + metaAt + 4);
    o.ucodeId = rd32(d + metaAt + 8);
    const yvak::u8* load = d + loadAt;
    o.dmemOffset = rd32(load + 8);
    o.dmemSize = rd32(load + 12);
    o.imemOffset = rd32(load + 20);
    o.imemSize = rd32(load + 24);
    if (o.patchLocation < o.dmemOffset) { o.problem = "подпись вне данных"; return o; }
    o.pkcDataOffset = o.patchLocation - o.dmemOffset;
    if (!fits(o.dataSize, o.imemOffset, o.imemSize) || !fits(o.dataSize, o.dmemOffset, o.dmemSize) ||
        !fits(o.dataSize, o.patchLocation, o.signatureSize)) {
        o.problem = "код за концом данных";
    }
    return o;
}

// Ноль в предохранителе значит "последняя подпись", иначе номер отсчитывается от
// версии файла. Возвращает -1, если подписи под эту версию нет.
inline int booterSignatureIndex(const BooterInfo& b, yvak::u32 fuseVersion) {
    if (!fuseVersion) return (int)b.signatureCount - 1;
    if (fuseVersion > b.fuseVersion) return -1;
    yvak::u32 index = b.fuseVersion - fuseVersion;
    return index < b.signatureCount ? (int)index : -1;
}

inline RiscvInfo parseBootloader(const yvak::u8* d, yvak::u64 len) {
    using namespace fw_detail;
    constexpr yvak::u32 DESC_SIZE = 56;
    RiscvInfo o;
    BinInfo b = parseBin(d, len);
    if (!b.ok || !fits(len, b.headerOffset, DESC_SIZE)) { o.problem = "нет заголовка загрузчика"; return o; }
    const yvak::u8* h = d + b.headerOffset;
    o.dataOffset = b.dataOffset;
    o.dataSize = b.dataSize;
    o.appVersion = rd32(h + 28);
    o.manifestOffset = rd32(h + 32);
    o.manifestSize = rd32(h + 36);
    o.monitorDataOffset = rd32(h + 40);
    o.monitorDataSize = rd32(h + 44);
    o.monitorCodeOffset = rd32(h + 48);
    o.monitorCodeSize = rd32(h + 52);
    if (!fits(o.dataSize, o.manifestOffset, o.manifestSize) ||
        !fits(o.dataSize, o.monitorDataOffset, o.monitorDataSize) ||
        !fits(o.dataSize, o.monitorCodeOffset, o.monitorCodeSize)) {
        o.problem = "части загрузчика за концом файла";
    }
    return o;
}

inline ElfSection findElfSection(const yvak::u8* d, yvak::u64 len, const char* name) {
    using namespace fw_detail;
    constexpr yvak::u32 ELF_HEADER = 64, SECTION_HEADER = 64;
    ElfSection out;
    if (!fits(len, 0, ELF_HEADER) || d[0] != 0x7F || d[1] != 'E' || d[2] != 'L' || d[3] != 'F' || d[4] != 2) return out;
    yvak::u64 table = rd64(d + 0x28);
    yvak::u32 entry = rd16(d + 0x3A), count = rd16(d + 0x3C), names = rd16(d + 0x3E);
    if (entry < SECTION_HEADER || names >= count || !fits(len, table, (yvak::u64)entry * count)) return out;
    yvak::u64 strings = rd64(d + table + names * entry + 0x18), stringsSize = rd64(d + table + names * entry + 0x20);
    if (!fits(len, strings, stringsSize)) return out;
    for (yvak::u32 i = 0; i < count; ++i) {
        const yvak::u8* s = d + table + i * entry;
        yvak::u64 at = strings + rd32(s);
        yvak::u64 k = 0;
        while (name[k] && at + k < strings + stringsSize && d[at + k] == (yvak::u8)name[k]) ++k;
        if (name[k] || at + k >= strings + stringsSize || d[at + k]) continue;
        out.offset = rd64(s + 0x18);
        out.size = rd64(s + 0x20);
        out.found = fits(len, out.offset, out.size);
        return out;
    }
    return out;
}
}
