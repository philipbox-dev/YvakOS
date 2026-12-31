// ЫвакОС - разбор того, что видеокарта NVIDIA сообщает о себе. Вынесено отдельно
// от железа: настоящая карта есть только на одном столе, а в QEMU её нет вовсе,
// поэтому всё, что можно проверить без неё, проверяется тестом на байтах.
#pragma once
#include "../types.h"

namespace yvak::nvidia {
constexpr yvak::u16 VENDOR_ID = 0x10DE;

// Tu102 первый, у кого дисплей и питание ведёт встроенный процессор GSP. Для всех
// карт начиная с него драйвер разговаривает не с регистрами, а с прошивкой.
constexpr yvak::u16 FIRST_GSP_CHIPSET = 0x162;

struct ChipId {
    yvak::u16 chipset = 0;
    yvak::u8 revision = 0;
};

struct RomInfo {
    bool valid = false;
    yvak::u16 vendor = 0, device = 0;
    yvak::u32 imageBytes = 0;
    yvak::u8 codeType = 0;
    bool lastImage = false;
};

// Обращение к выключенному блоку карта не роняет, а отвечает 0xBADxxxxx. Все
// единицы приходят, когда карты на шине нет или она не отвечает.
inline bool isBadRead(yvak::u32 v) {
    return v == 0xFFFFFFFFu || v == 0 || (v & 0xFFF00000u) == 0xBAD00000u;
}

// То же для регистров, где ноль это законное значение, а не отсутствие ответа.
inline bool isBadReadNonZero(yvak::u32 v) { return v != 0 && isBadRead(v); }

// NV_PMC_BOOT_0: архитектура в 28:24, модель внутри неё в 23:20, ревизия в младшем байте.
inline ChipId decodeBoot0(yvak::u32 boot0) {
    ChipId id;
    id.chipset = (yvak::u16)((boot0 >> 20) & 0x1FF);
    id.revision = (yvak::u8)(boot0 & 0xFF);
    return id;
}

inline const char* chipName(yvak::u16 chipset) {
    switch (chipset) {
    case 0x162: return "TU102";
    case 0x164: return "TU104";
    case 0x166: return "TU106";
    case 0x167: return "TU117";
    case 0x168: return "TU116";
    case 0x172: return "GA102";
    case 0x173: return "GA103";
    case 0x174: return "GA104";
    case 0x176: return "GA106";
    case 0x177: return "GA107";
    case 0x192: return "AD102";
    case 0x193: return "AD103";
    case 0x194: return "AD104";
    case 0x196: return "AD106";
    case 0x197: return "AD107";
    default: return nullptr;
    }
}

inline const char* familyName(yvak::u16 chipset) {
    switch (chipset & 0x1F0) {
    case 0x160: return "Turing";
    case 0x170: return "Ampere";
    case 0x190: return "Ada Lovelace";
    case 0x1A0: return "Blackwell";
    default: return nullptr;
    }
}

// Сырые значения регистров состояния, адреса в nvidia.cpp.
struct FalconRegs {
    yvak::u32 cpuctl = 0, riscvCpuctl = 0, mailbox0 = 0, mailbox1 = 0, os = 0;
};

struct StateRegs {
    yvak::u32 gfwMask = 0, gfwBoot = 0, bootStage3 = 0;
    yvak::u32 memoryRange = 0, usableMb = 0, displayFuse = 0;
    yvak::u32 vgaWorkspace = 0, wpr2Lo = 0, wpr2Hi = 0;
    FalconRegs gsp, sec2;
};

struct CardState {
    bool gfwReadable = false, gfwDone = false, displayPresent = false;
    bool wpr2Set = false, vgaWorkspaceValid = false, ecc = false;
    yvak::u8 gfwProgress = 0;
    yvak::u32 vidmemMb = 0, usableMb = 0;
    yvak::u64 wpr2Lo = 0, wpr2Hi = 0, vgaWorkspace = 0;
};

// Где начинается рабочая область VGA. Верх памяти минус 1 МиБ верен не всегда: адрес
// хранит дисплейный блок, а booter сверяет с ним описание WPR. FWSEC адрес не проверяет,
// поэтому его успех здесь ничего не доказывал.
inline yvak::u64 vgaWorkspaceBase(yvak::u64 fbBytes, const CardState& s) {
    constexpr yvak::u64 PRAMIN_SIZE = 1ull << 20, VBIOS_WORKSPACE_SIZE = 128ull << 10;
    yvak::u64 base = fbBytes - PRAMIN_SIZE;
    if (!s.displayPresent || !s.vgaWorkspaceValid) return base;
    return s.vgaWorkspace < base ? fbBytes - VBIOS_WORKSPACE_SIZE : s.vgaWorkspace;
}

struct FalconState {
    bool falconReadable = false, riscvReadable = false;
    bool halted = false, riscvActive = false, riscvHalted = false;
};

inline FalconState decodeFalcon(yvak::u32 cpuctl, yvak::u32 riscvCpuctl) {
    // Заглушка 0xBADxxxxx это отказ, а не значение: на RTX 4060 биты из неё честно
    // складывались в "RISC-V выключен", хотя регистр просто не ответил.
    FalconState f;
    f.falconReadable = !isBadReadNonZero(cpuctl);
    f.riscvReadable = !isBadReadNonZero(riscvCpuctl);
    if (f.falconReadable) f.halted = (cpuctl & (1u << 4)) != 0;
    if (f.riscvReadable) {
        f.riscvActive = (riscvCpuctl & (1u << 7)) != 0;
        f.riscvHalted = (riscvCpuctl & (1u << 4)) != 0;
    }
    return f;
}

// Защита области GFW снимается самой картой в конце загрузки. Пока бит 0 маски не
// поднят, значение читать бессмысленно: карта ответит заглушкой.
inline CardState decodeState(const StateRegs& r) {
    CardState s;
    constexpr yvak::u32 PAGE_SHIFT = 12, WPR_FIELD_SHIFT = 4, VGA_FIELD_SHIFT = 8, VGA_ADDR_SHIFT = 16;
    s.gfwReadable = (r.gfwMask & 1) != 0 && !isBadRead(r.gfwMask);
    s.gfwProgress = (yvak::u8)(r.gfwBoot & 0xFF);
    s.gfwDone = s.gfwReadable && s.gfwProgress == 0xFF;
    s.displayPresent = !isBadReadNonZero(r.displayFuse) && !(r.displayFuse & 1);
    yvak::u32 mag = (r.memoryRange >> 4) & 0x3F, scale = r.memoryRange & 0xF;
    s.ecc = (r.memoryRange & (1u << 30)) != 0;
    s.vidmemMb = mag << scale;
    s.usableMb = r.usableMb;
    if (!isBadReadNonZero(r.wpr2Hi) && !isBadReadNonZero(r.wpr2Lo) && (r.wpr2Hi >> WPR_FIELD_SHIFT)) {
        s.wpr2Set = true;
        s.wpr2Lo = (yvak::u64)(r.wpr2Lo >> WPR_FIELD_SHIFT) << PAGE_SHIFT;
        s.wpr2Hi = (yvak::u64)(r.wpr2Hi >> WPR_FIELD_SHIFT) << PAGE_SHIFT;
    }
    s.vgaWorkspaceValid = !isBadReadNonZero(r.vgaWorkspace) && (r.vgaWorkspace & (1u << 3));
    if (s.vgaWorkspaceValid) s.vgaWorkspace = (yvak::u64)(r.vgaWorkspace >> VGA_FIELD_SHIFT) << VGA_ADDR_SHIFT;
    return s;
}

// Сколько памяти считать от верха карты. Начиная с GA102 верхние мегабайты занимает
// сама карта, и правду говорит регистр доступной памяти. Первая версия брала полный
// размер, как на Turing: FRTS легла выше доступной области, и FWSEC ответил ошибкой 0xbf.
inline yvak::u64 usableFbBytes(yvak::u16 chipset, const CardState& s) {
    constexpr yvak::u16 FIRST_USABLE_REGISTER = 0x172;
    constexpr yvak::u32 MB_SHIFT = 20;
    yvak::u32 mb = chipset >= FIRST_USABLE_REGISTER ? s.usableMb : s.vidmemMb;
    return (yvak::u64)mb << MB_SHIFT;
}

inline bool needsGsp(yvak::u16 chipset) { return chipset >= FIRST_GSP_CHIPSET; }

// Запуск GSP и вывод на экран написаны под Ada (RTX 40, AD10x) и прошивку 570.144.
// Остальным картам незачем читать с флешки 70 МБ прошивки: на M6400 (G92, USB 2.0)
// это держало загрузку до сторожа.
constexpr yvak::u16 FIRST_ADA_CHIPSET = 0x190, LAST_ADA_CHIPSET = 0x19F;
// Поколение по номеру PCI: видно, даже когда карта спит и регистры молчат (ноутбуки с двумя
// видеокартами). Ada, то есть RTX 40, занимает 26xx-28xx.
inline bool adaDevice(yvak::u16 device) { return device >= 0x2600 && device <= 0x28FF; }

inline bool driverSupports(yvak::u16 chipset) { return chipset >= FIRST_ADA_CHIPSET && chipset <= LAST_ADA_CHIPSET; }

// Заголовок образа VBIOS: сигнатура 55 AA, по смещению 0x18 ссылка на структуру
// PCIR, а в ней код производителя, размер в блоках по 512 байт и тип кода.
inline RomInfo parseRom(const yvak::u8* rom, int len) {
    RomInfo info;
    if (len < 0x1A || rom[0] != 0x55 || rom[1] != 0xAA) return info;
    int pcir = rom[0x18] | (rom[0x19] << 8);
    if (pcir < 0x1A || pcir + 0x18 > len) return info;
    const yvak::u8* p = rom + pcir;
    if (p[0] != 'P' || p[1] != 'C' || p[2] != 'I' || p[3] != 'R') return info;
    info.valid = true;
    info.vendor = (yvak::u16)(p[4] | (p[5] << 8));
    info.device = (yvak::u16)(p[6] | (p[7] << 8));
    info.imageBytes = (yvak::u32)(p[0x10] | (p[0x11] << 8)) * 512;
    info.codeType = p[0x14];
    info.lastImage = (p[0x15] & 0x80) != 0;
    return info;
}
}
