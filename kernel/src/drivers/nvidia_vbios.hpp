// ЫвакОС - разбор VBIOS карт NVIDIA. Железа здесь нет, только байты: так весь разбор
// проверяется тестом и на сохранённом дампе, а карта нужна только чтобы его получить.
// FWSEC это подписанная программа из VBIOS, с неё начинается запуск GSP на Turing и новее.
#pragma once
#include "../types.h"

namespace yvak::nvidia {
constexpr yvak::u8 IMAGE_PC_AT = 0x00, IMAGE_EFI = 0x03, IMAGE_NBSI = 0x70, IMAGE_FWSEC = 0xE0;
constexpr yvak::u32 ROM_BLOCK = 512;
constexpr int MAX_ROM_IMAGES = 16;
constexpr yvak::u8 BIT_TOKEN_FALCON = 0x70;
constexpr yvak::u8 APP_FWSEC_PROD = 0x85;

struct RomImage {
    yvak::u32 offset = 0, size = 0;
    yvak::u8 type = 0;
};

struct RomLayout {
    RomImage images[MAX_ROM_IMAGES];
    int count = 0;
    bool complete = false;      // дошли до образа с пометкой "последний"
    bool truncated = false;     // данных пока мало, надо дочитать ещё
    const char* problem = nullptr;
};

struct FwsecInfo {
    bool found = false;
    const char* problem = nullptr;
    yvak::u32 sectionOffset = 0;     // где в ROM начинаются образы FWSEC
    yvak::u32 lookupOffset = 0;      // таблица программ Falcon, от начала ROM
    yvak::u32 ucodeOffset = 0;       // дескриптор FWSEC, от начала ROM
    yvak::u32 descriptorSize = 0, storedSize = 0, imemSize = 0, dmemSize = 0;
    yvak::u8 descriptorVersion = 0, ucodeId = 0, signatureCount = 0;
    yvak::u32 pkcDataOffset = 0, interfaceOffset = 0;
    yvak::u32 imemPhysBase = 0, dmemPhysBase = 0;
    yvak::u16 engineMask = 0, signatureVersions = 0;
};

// Всё, что нужно для запуска FWSEC-FRTS, посчитанное заранее. Здесь нет ни одной записи.
struct FwsecPlan {
    bool ok = false;
    const char* problem = nullptr;
    yvak::u32 fuseVersion = 0, signatureIndex = 0;
    yvak::u32 signatureRomOffset = 0;  // какую подпись взять, от начала ROM
    yvak::u32 signaturePatch = 0;      // куда её положить, от начала кода
    yvak::u32 mapperOffset = 0;        // DMAP, от начала кода
    yvak::u32 commandOffset = 0;       // буфер команды, от начала кода
    yvak::u32 commandSize = 0;
    yvak::u64 vgaBase = 0, frtsAddr = 0, frtsSize = 0;
};

namespace vbios_detail {
inline yvak::u32 rd16(const yvak::u8* p) { return (yvak::u32)p[0] | ((yvak::u32)p[1] << 8); }
inline yvak::u32 rd32(const yvak::u8* p) { return rd16(p) | (rd16(p + 2) << 16); }
inline bool tag(const yvak::u8* p, const char* s) {
    return p[0] == (yvak::u8)s[0] && p[1] == (yvak::u8)s[1] && p[2] == (yvak::u8)s[2] && p[3] == (yvak::u8)s[3];
}
inline bool fits(yvak::u32 len, yvak::u32 off, yvak::u32 size) { return off <= len && size <= len - off; }
}

// Обходит образы подряд. Размер берём из NPDE, если он есть: на картах NVIDIA поле
// PCIR описывает весь набор, а не один образ.
inline void walkRom(const yvak::u8* rom, yvak::u32 len, RomLayout& out) {
    using namespace vbios_detail;
    out = RomLayout{};
    constexpr yvak::u32 ROM_HEADER = 0x1A, PCIR_SIZE = 0x18, NPDE_SIZE = 0x0B;
    yvak::u32 off = 0;
    while (out.count < MAX_ROM_IMAGES) {
        if (!fits(len, off, ROM_HEADER)) { out.truncated = true; return; }
        yvak::u32 sig = rd16(rom + off);
        if (sig != 0xAA55 && sig != 0x4E56) { out.problem = "нет подписи образа"; return; }
        yvak::u32 pcir = rd16(rom + off + 0x18);
        if (!fits(len, off + pcir, PCIR_SIZE)) { out.truncated = true; return; }
        const yvak::u8* p = rom + off + pcir;
        if (!tag(p, "PCIR") && !tag(p, "NPDS")) { out.problem = "нет структуры PCIR"; return; }
        yvak::u32 size = rd16(p + 0x10) * ROM_BLOCK;
        yvak::u8 type = p[0x14];
        bool last = (p[0x15] & 0x80) != 0;
        yvak::u32 npde = off + ((pcir + rd16(p + 0x0A) + 0x0F) & ~0x0Fu);
        if (fits(len, npde, NPDE_SIZE) && tag(rom + npde, "NPDE") && rd16(rom + npde + 8)) {
            size = rd16(rom + npde + 8) * ROM_BLOCK;
            last = (rom[npde + 0x0A] & 0x80) != 0;
        }
        if (type == IMAGE_NBSI) last = true;
        if (!size) { out.problem = "образ нулевого размера"; return; }
        if (!fits(len, off, size)) { out.truncated = true; return; }
        out.images[out.count].offset = off;
        out.images[out.count].size = size;
        out.images[out.count].type = type;
        ++out.count;
        if (last) { out.complete = true; return; }
        off = (off + size + ROM_BLOCK - 1) & ~(ROM_BLOCK - 1);
    }
    out.problem = "слишком много образов, я чет запутался";
}

namespace vbios_detail {
// Ссылка на таблицу Falcon лежит в разделе 0x70 таблицы BIT образа PC-AT.
inline bool falconPointer(const yvak::u8* image, yvak::u32 size, yvak::u32& pointer) {
    static constexpr yvak::u8 BIT_ID[6] = { 0xFF, 0xB8, 'B', 'I', 'T', 0 };
    constexpr yvak::u32 BIT_HEADER = 12, TOKEN_SIZE = 6;
    for (yvak::u32 at = 0; fits(size, at, BIT_HEADER); ++at) {
        bool same = true;
        for (int i = 0; i < 6 && same; ++i) same = image[at + i] == BIT_ID[i];
        if (!same) continue;
        yvak::u32 headerSize = image[at + 8], tokenSize = image[at + 9], tokens = image[at + 10];
        if (tokenSize < TOKEN_SIZE) return false;
        for (yvak::u32 i = 0; i < tokens; ++i) {
            yvak::u32 entry = at + headerSize + i * tokenSize;
            if (!fits(size, entry, TOKEN_SIZE)) return false;
            if (image[entry] != BIT_TOKEN_FALCON) continue;
            yvak::u32 data = rd16(image + entry + 4);
            if (!fits(size, data, 4)) return false;
            pointer = rd32(image + data);
            return true;
        }
        return false;
    }
    return false;
}

inline bool readDescriptor(const yvak::u8* d, yvak::u32 available, FwsecInfo& out) {
    constexpr yvak::u32 V2_SIZE = 60, V3_SIZE = 44;
    if (available < 4) return false;
    out.descriptorVersion = d[1];
    out.descriptorSize = rd32(d) >> 16;
    if (out.descriptorVersion == 3) {
        if (available < V3_SIZE) return false;
        out.storedSize = rd32(d + 4);
        out.pkcDataOffset = rd32(d + 8);
        out.interfaceOffset = rd32(d + 12);
        out.imemPhysBase = rd32(d + 16);
        out.imemSize = rd32(d + 20);
        out.dmemPhysBase = rd32(d + 28);
        out.dmemSize = rd32(d + 32);
        out.engineMask = (yvak::u16)rd16(d + 36);
        out.ucodeId = d[38];
        out.signatureCount = d[39];
        out.signatureVersions = (yvak::u16)rd16(d + 40);
    } else if (out.descriptorVersion == 2) {
        if (available < V2_SIZE) return false;
        out.storedSize = rd32(d + 4);
        out.imemSize = rd32(d + 24);
        out.dmemSize = rd32(d + 48);
    } else return false;
    return true;
}
}

// Ссылки в VBIOS считают образ PC-AT и образы FWSEC идущими подряд, хотя между ними
// в ROM лежит EFI. Поэтому от ссылки отнимается размер PC-AT и прибавляется начало FWSEC.
inline FwsecInfo findFwsec(const yvak::u8* rom, yvak::u32 len, const RomLayout& layout) {
    using namespace vbios_detail;
    FwsecInfo out;
    const RomImage* at = nullptr;
    const RomImage* sec = nullptr;
    for (int i = 0; i < layout.count; ++i) {
        const RomImage& im = layout.images[i];
        if (im.type == IMAGE_PC_AT && !at) at = &im;
        if (im.type == IMAGE_FWSEC && !sec) sec = &im;
    }
    if (!at) { out.problem = "нет образа PC-AT"; return out; }
    if (!sec) { out.problem = "нет образа FWSEC"; return out; }
    out.sectionOffset = sec->offset;
    yvak::u32 pointer = 0;
    if (!falconPointer(rom + at->offset, at->size, pointer)) { out.problem = "нет раздела Falcon в BIT"; return out; }
    if (pointer < at->size) { out.problem = "ссылка на таблицу Falcon мимо FWSEC"; return out; }
    out.lookupOffset = sec->offset + (pointer - at->size);
    if (!fits(len, out.lookupOffset, 4)) { out.problem = "таблица Falcon за концом ROM"; return out; }
    const yvak::u8* table = rom + out.lookupOffset;
    yvak::u32 headerLen = table[1], entryLen = table[2], entries = table[3];
    if (entryLen < 6 || !fits(len, out.lookupOffset, headerLen + entries * entryLen)) {
        out.problem = "таблица Falcon повреждена, скорее в excel восстанавливай!";
        return out;
    }
    for (yvak::u32 i = 0; i < entries; ++i) {
        const yvak::u8* e = table + headerLen + i * entryLen;
        if (e[0] != APP_FWSEC_PROD) continue;
        yvak::u32 data = rd32(e + 2);
        if (data < at->size) { out.problem = "ссылка на FWSEC мимо образа"; return out; }
        out.ucodeOffset = sec->offset + (data - at->size);
        if (!fits(len, out.ucodeOffset, 4) || !readDescriptor(rom + out.ucodeOffset, len - out.ucodeOffset, out)) {
            out.problem = "неизвестный дескриптор FWSEC";
            return out;
        }
        if (!fits(len, out.ucodeOffset, out.descriptorSize + out.imemSize + out.dmemSize)) {
            out.problem = "код FWSEC за концом ROM";
            return out;
        }
        out.found = true;
        return out;
    }
    out.problem = "в таблице нет боевого FWSEC";
    return out;
}

// Предохранитель FPF хранит версию единичными битами: версия это номер старшего бита.
inline yvak::u32 fuseVersionOf(yvak::u32 fuse) {
    yvak::u32 version = 0;
    for (fuse &= 0xFFFF; fuse; fuse >>= 1) ++version;
    return version;
}

namespace vbios_detail {
inline bool selectSignature(const FwsecInfo& f, yvak::u32 fuseVersion, FwsecPlan& plan) {
    constexpr yvak::u32 SIGNATURE_SIZE = 384, DESCRIPTOR_V3 = 44;
    if (f.descriptorVersion != 3) { plan.problem = "нужен дескриптор v3"; return false; }
    if (fuseVersion > 15 || !(f.signatureVersions & (1u << fuseVersion))) {
        plan.problem = "нет подписи под версию предохранителя";
        return false;
    }
    yvak::u32 below = f.signatureVersions & ((1u << fuseVersion) - 1);
    while (below) { plan.signatureIndex += below & 1; below >>= 1; }
    if (plan.signatureIndex >= f.signatureCount) { plan.problem = "подписей меньше, чем версий"; return false; }
    plan.signatureRomOffset = f.ucodeOffset + DESCRIPTOR_V3 + plan.signatureIndex * SIGNATURE_SIZE;
    plan.signaturePatch = f.imemSize + f.pkcDataOffset;
    if (plan.signaturePatch + SIGNATURE_SIZE > f.imemSize + f.dmemSize) {
        plan.problem = "подпись не влезает в код";
        return false;
    }
    return true;
}

inline bool findMapper(const yvak::u8* code, const FwsecInfo& f, FwsecPlan& plan) {
    constexpr yvak::u32 APPIF_DMEMMAPPER = 4, MAPPER_SIZE = 64, FRTS_COMMAND_SIZE = 44;
    yvak::u32 total = f.imemSize + f.dmemSize, table = f.imemSize + f.interfaceOffset;
    if (!fits(total, table, 4) || code[table] != 1) { plan.problem = "нет таблицы интерфейсов"; return false; }
    yvak::u32 headerSize = code[table + 1], entrySize = code[table + 2], entries = code[table + 3];
    for (yvak::u32 i = 0; i < entries; ++i) {
        yvak::u32 e = table + headerSize + i * entrySize;
        if (!fits(total, e, 8)) break;
        if (rd32(code + e) != APPIF_DMEMMAPPER) continue;
        yvak::u32 mapper = f.imemSize + rd32(code + e + 4);
        if (!fits(total, mapper, MAPPER_SIZE) || !tag(code + mapper, "DMAP")) { plan.problem = "нет DMAP"; return false; }
        plan.mapperOffset = mapper;
        plan.commandOffset = f.imemSize + rd32(code + mapper + 8);
        plan.commandSize = rd32(code + mapper + 12);
        if (plan.commandSize < FRTS_COMMAND_SIZE || !fits(total, plan.commandOffset, FRTS_COMMAND_SIZE)) {
            plan.problem = "буфер команды мал";
            return false;
        }
        return true;
    }
    plan.problem = "нет записи DMEMMAPPER";
    return false;
}
}

// Рабочая область VGA у нас не задана, поэтому она занимает последний мегабайт, а
// FRTS ложится сразу под неё с выравниванием на 128 КиБ, как в драйвере nova.
inline FwsecPlan planFwsec(const yvak::u8* rom, yvak::u32 len, const FwsecInfo& f, yvak::u32 fuse, yvak::u64 vidmemBytes, yvak::u64 vgaBase) {
    using namespace vbios_detail;
    constexpr yvak::u64 ONE_MB = 1ull << 20, FRTS_ALIGN = 128ull << 10;
    FwsecPlan plan;
    if (!f.found) { plan.problem = f.problem; return plan; }
    if (vidmemBytes <= 3 * ONE_MB) { plan.problem = "не прочитан размер видеопамяти"; return plan; }
    plan.fuseVersion = fuseVersionOf(fuse);
    if (!selectSignature(f, plan.fuseVersion, plan)) return plan;
    yvak::u32 code = f.ucodeOffset + f.descriptorSize;
    if (!fits(len, code, f.imemSize + f.dmemSize)) { plan.problem = "код FWSEC за концом ROM"; return plan; }
    if (!findMapper(rom + code, f, plan)) return plan;
    constexpr yvak::u32 SIGNATURE_SIZE = 384, MAPPER_SIZE = 64, COMMAND_SIZE = 44;
    auto hitsSignature = [&](yvak::u32 at, yvak::u32 size) {
        return at < plan.signaturePatch + SIGNATURE_SIZE && plan.signaturePatch < at + size;
    };
    if (hitsSignature(plan.mapperOffset, MAPPER_SIZE) || hitsSignature(plan.commandOffset, COMMAND_SIZE)) {
        plan.problem = "подпись наезжает на команду";
        return plan;
    }
    plan.vgaBase = vgaBase;
    plan.frtsSize = ONE_MB;
    plan.frtsAddr = (plan.vgaBase & ~(FRTS_ALIGN - 1)) - plan.frtsSize;
    plan.ok = true;
    return plan;
}

namespace vbios_detail {
inline void put32(yvak::u8* p, yvak::u32 v) {
    for (int i = 0; i < 4; ++i) p[i] = (yvak::u8)(v >> (i * 8));
}
}

// Готовит код FWSEC к запуску: копирует его из ROM и вписывает подпись и команду FRTS.
// out должен вмещать imemSize + dmemSize байт. Работает только с памятью.
inline void buildFwsecImage(const yvak::u8* rom, const FwsecInfo& f, const FwsecPlan& p, yvak::u8* out) {
    using namespace vbios_detail;
    constexpr yvak::u32 SIGNATURE_SIZE = 384, INIT_CMD = 44, CMD_FRTS = 0x15;
    constexpr yvak::u32 READ_VBIOS_SIZE = 24, READ_VBIOS_FLAGS = 2, REGION_SIZE = 20, REGION_FB = 2, PAGE_SHIFT = 12;
    const yvak::u8* code = rom + f.ucodeOffset + f.descriptorSize;
    yvak::u32 total = f.imemSize + f.dmemSize;
    for (yvak::u32 i = 0; i < total; ++i) out[i] = code[i];
    const yvak::u8* sig = rom + p.signatureRomOffset;
    for (yvak::u32 i = 0; i < SIGNATURE_SIZE; ++i) out[p.signaturePatch + i] = sig[i];
    put32(out + p.mapperOffset + INIT_CMD, CMD_FRTS);
    yvak::u8* cmd = out + p.commandOffset;
    for (yvak::u32 i = 0; i < READ_VBIOS_SIZE + REGION_SIZE; ++i) cmd[i] = 0;
    put32(cmd, 1);
    put32(cmd + 4, READ_VBIOS_SIZE);
    put32(cmd + 20, READ_VBIOS_FLAGS);
    yvak::u8* region = cmd + READ_VBIOS_SIZE;
    put32(region, 1);
    put32(region + 4, REGION_SIZE);
    put32(region + 8, (yvak::u32)(p.frtsAddr >> PAGE_SHIFT));
    put32(region + 12, (yvak::u32)(p.frtsSize >> PAGE_SHIFT));
    put32(region + 16, REGION_FB);
}

inline const char* imageTypeName(yvak::u8 type) {
    switch (type) {
    case IMAGE_PC_AT: return "PC-AT";
    case IMAGE_EFI: return "EFI";
    case IMAGE_NBSI: return "NBSI";
    case IMAGE_FWSEC: return "FWSEC";
    default: return "другой";
    }
}
}
