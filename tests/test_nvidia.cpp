// ЫвакОС - проверка разбора идентификаторов видеокарты NVIDIA на готовых байтах.
#include <cassert>
#include <cstdio>
#include <cstring>
#include "drivers/nvidia_id.hpp"

using namespace yvak;
using namespace yvak::nvidia;

static void recognisesAd107() {
    ChipId id = decodeBoot0(0x197000A1);
    assert(id.chipset == 0x197 && id.revision == 0xA1);
    assert(!strcmp(chipName(id.chipset), "AD107"));
    assert(!strcmp(familyName(id.chipset), "Ada Lovelace"));
    assert(needsGsp(id.chipset));
}

static void oldCardsDoNotNeedGsp() {
    assert(!needsGsp(decodeBoot0(0x138000A2).chipset));
    assert(chipName(0x138) == nullptr && familyName(0x138) == nullptr);
}

static void badReadsAreRejected() {
    assert(isBadRead(0xFFFFFFFF));
    assert(isBadRead(0));
    assert(isBadRead(0xBAD00200));
    assert(!isBadRead(0x197000A1));
}

static void readsPcirHeader() {
    u8 rom[0x200] = {};
    rom[0] = 0x55; rom[1] = 0xAA;
    rom[0x18] = 0x40;
    u8* p = rom + 0x40;
    memcpy(p, "PCIR", 4);
    p[4] = 0xDE; p[5] = 0x10; p[6] = 0x82; p[7] = 0x28;
    p[0x10] = 0x80; p[0x14] = 0x00; p[0x15] = 0x80;
    RomInfo r = parseRom(rom, sizeof rom);
    assert(r.valid && r.vendor == VENDOR_ID && r.device == 0x2882);
    assert(r.imageBytes == 0x80 * 512 && r.codeType == 0 && r.lastImage);
}

static void rejectsBrokenRom() {
    u8 rom[0x200] = {};
    assert(!parseRom(rom, sizeof rom).valid);
    rom[0] = 0x55; rom[1] = 0xAA; rom[0x18] = 0xFF; rom[0x19] = 0xFF;
    assert(!parseRom(rom, sizeof rom).valid);
    rom[0x18] = 0x40; rom[0x19] = 0;
    assert(!parseRom(rom, sizeof rom).valid);
    assert(!parseRom(rom, 4).valid);
}

static StateRegs freshCard() {
    StateRegs r;
    r.gfwMask = 1; r.gfwBoot = 0xFF; r.memoryRange = (2u << 4) | 12;
    r.usableMb = 8192; r.displayFuse = 0;
    r.vgaWorkspace = 0x00FFFF08; r.wpr2Lo = 0; r.wpr2Hi = 0;
    return r;
}

static void readsFinishedBoot() {
    CardState s = decodeState(freshCard());
    assert(s.gfwReadable && s.gfwDone && s.displayPresent && !s.wpr2Set);
    assert(s.vidmemMb == 8192 && s.usableMb == 8192 && !s.ecc);
    assert(s.vgaWorkspaceValid && s.vgaWorkspace == 0xFFFF0000ull);
}

static void hiddenGfwIsNotReported() {
    StateRegs r = freshCard();
    r.gfwMask = 0; r.gfwBoot = 0xBADF1000;
    CardState s = decodeState(r);
    assert(!s.gfwReadable && !s.gfwDone);
}

static void decodesWpr2Range() {
    StateRegs r = freshCard();
    r.wpr2Lo = 0x001FF100; r.wpr2Hi = 0x001FFFA0;
    CardState s = decodeState(r);
    assert(s.wpr2Set && s.wpr2Lo == 0x1FF10000ull && s.wpr2Hi == 0x1FFFA000ull);
}

static void readsFalconFlags() {
    FalconState f = decodeFalcon(0x10, 0x90);
    assert(f.halted && f.riscvActive && f.riscvHalted);
    f = decodeFalcon(0, 0);
    assert(!f.halted && !f.riscvActive);
    // Ответы настоящей RTX 4060: заглушка не должна читаться как состояние.
    f = decodeFalcon(0x10, 0xBADF5620);
    assert(f.falconReadable && f.halted && !f.riscvReadable);
    f = decodeFalcon(0xBADF5620, 0x10);
    assert(!f.falconReadable && f.riscvReadable && f.riscvHalted);
}

// Значения настоящей RTX 4060: 8192 МиБ всего, 8188 доступно.
static void adaCountsFromUsableMemory() {
    CardState s;
    s.vidmemMb = 8192; s.usableMb = 8188;
    assert(usableFbBytes(0x197, s) == 0x1FFC00000ull);
    assert(usableFbBytes(0x172, s) == 0x1FFC00000ull);
    assert(usableFbBytes(0x166, s) == 0x200000000ull);
}

static void vgaBaseFollowsNova() {
    constexpr u64 FB = 0x1FFC00000ull, TOP_MB = FB - (1ull << 20);
    CardState s;
    assert(vgaWorkspaceBase(FB, s) == TOP_MB);
    s.displayPresent = true;
    assert(vgaWorkspaceBase(FB, s) == TOP_MB);
    s.vgaWorkspaceValid = true; s.vgaWorkspace = 0x1FFB80000ull;
    assert(vgaWorkspaceBase(FB, s) == 0x1FFB80000ull);
    s.vgaWorkspace = 0x1000000ull;
    assert(vgaWorkspaceBase(FB, s) == FB - (128ull << 10));
    s.displayPresent = false;
    assert(vgaWorkspaceBase(FB, s) == TOP_MB);
}

static void generationByPciId() {
    assert(nvidia::adaDevice(0x2882));       // RTX 4060
    assert(!nvidia::adaDevice(0x25AC));      // RTX 3050 в ноутбуке
    assert(!nvidia::adaDevice(0x2C02));      // RTX 50
}

int main() {
    generationByPciId();
    vgaBaseFollowsNova();
    adaCountsFromUsableMemory();
    readsFinishedBoot(); hiddenGfwIsNotReported(); decodesWpr2Range(); readsFalconFlags();
    recognisesAd107(); oldCardsDoNotNeedGsp(); badReadsAreRejected();
    readsPcirHeader(); rejectsBrokenRom();
    puts("тест идентификаторов NVIDIA пройден");
}
