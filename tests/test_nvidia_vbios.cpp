// ЫвакОС - разбор VBIOS на собранном вручную образе: PC-AT, EFI и два куска FWSEC.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include "drivers/nvidia_vbios.hpp"

using namespace yvak;
using namespace yvak::nvidia;

static void put16(std::vector<u8>& r, u32 at, u32 v) { r[at] = (u8)v; r[at + 1] = (u8)(v >> 8); }
static void put32(std::vector<u8>& r, u32 at, u32 v) { put16(r, at, v & 0xFFFF); put16(r, at + 2, v >> 16); }

static void image(std::vector<u8>& r, u32 at, u32 blocks, u8 type, bool last, const char* sig = "PCIR") {
    constexpr u32 PCIR = 0x40, PCIR_LEN = 0x18, NPDE = 0x60;
    put16(r, at, 0xAA55);
    put16(r, at + 0x18, PCIR);
    memcpy(&r[at + PCIR], sig, 4);
    put16(r, at + PCIR + 0x0A, PCIR_LEN);
    // PCIR намеренно врёт про размер: верить надо NPDE.
    put16(r, at + PCIR + 0x10, 0x7FFF);
    r[at + PCIR + 0x14] = type;
    memcpy(&r[at + NPDE], "NPDE", 4);
    put16(r, at + NPDE + 8, blocks);
    r[at + NPDE + 0x0A] = last ? 0x80 : 0;
}

// PC-AT 2 блока, EFI 1 блок, FWSEC 1 + 2 блока.
static constexpr u32 AT_SIZE = 2 * 512, EFI_AT = AT_SIZE, SEC_AT = EFI_AT + 512;

static std::vector<u8> makeRom(u8 version) {
    std::vector<u8> r(SEC_AT + 3 * 512);
    image(r, 0, 2, IMAGE_PC_AT, false);
    image(r, EFI_AT, 1, IMAGE_EFI, false);
    image(r, SEC_AT, 1, IMAGE_FWSEC, false, "NPDS");
    image(r, SEC_AT + 512, 2, IMAGE_FWSEC, true, "NPDS");

    constexpr u32 BIT = 0x100, TOKENS = BIT + 12, POINTER = 0x180, TABLE = 0x90, UCODE = 0x300;
    const u8 id[] = { 0xFF, 0xB8, 'B', 'I', 'T', 0 };
    memcpy(&r[BIT], id, 6);
    r[BIT + 8] = 12; r[BIT + 9] = 6; r[BIT + 10] = 2;
    r[TOKENS] = 0x32;
    r[TOKENS + 6] = BIT_TOKEN_FALCON;
    put16(r, TOKENS + 6 + 4, POINTER);
    put32(r, POINTER, AT_SIZE + TABLE);

    u32 t = SEC_AT + TABLE;
    r[t] = 1; r[t + 1] = 4; r[t + 2] = 6; r[t + 3] = 2;
    r[t + 4] = 0x45;
    r[t + 10] = APP_FWSEC_PROD;
    put32(r, t + 12, AT_SIZE + UCODE);

    u32 d = SEC_AT + UCODE;
    r[d + 1] = version;
    put16(r, d + 2, 44);
    put32(r, d + 4, 0x120);
    if (version == 3) {
        put32(r, d + 20, 0x100);
        put32(r, d + 32, 0x20);
        r[d + 38] = 7; r[d + 39] = 3;
    } else {
        put32(r, d + 24, 0x100);
        put32(r, d + 48, 0x20);
    }
    return r;
}

static void walksImagesByNpde() {
    auto r = makeRom(3);
    RomLayout l;
    walkRom(r.data(), (u32)r.size(), l);
    assert(l.complete && !l.truncated && !l.problem && l.count == 4);
    assert(l.images[0].size == AT_SIZE && l.images[1].type == IMAGE_EFI);
    assert(l.images[2].offset == SEC_AT && l.images[3].size == 2 * 512);
}

static void asksForMoreWhenCut() {
    auto r = makeRom(3);
    RomLayout l;
    walkRom(r.data(), SEC_AT + 100, l);
    assert(!l.complete && l.truncated && !l.problem && l.count == 2);
    walkRom(r.data(), 8, l);
    assert(l.truncated && l.count == 0);
}

static void stopsOnGarbage() {
    std::vector<u8> r(4096, 0xFF);
    RomLayout l;
    walkRom(r.data(), (u32)r.size(), l);
    assert(l.problem && !l.complete);
}

static void findsFwsecPastEfi() {
    auto r = makeRom(3);
    RomLayout l;
    walkRom(r.data(), (u32)r.size(), l);
    FwsecInfo f = findFwsec(r.data(), (u32)r.size(), l);
    assert(f.found && !f.problem);
    assert(f.lookupOffset == SEC_AT + 0x90 && f.ucodeOffset == SEC_AT + 0x300);
    assert(f.descriptorVersion == 3 && f.descriptorSize == 44 && f.storedSize == 0x120);
    assert(f.imemSize == 0x100 && f.dmemSize == 0x20 && f.ucodeId == 7 && f.signatureCount == 3);
}

static void readsOlderDescriptor() {
    auto r = makeRom(2);
    RomLayout l;
    walkRom(r.data(), (u32)r.size(), l);
    FwsecInfo f = findFwsec(r.data(), (u32)r.size(), l);
    assert(f.found && f.descriptorVersion == 2 && f.imemSize == 0x100 && f.dmemSize == 0x20);
}

static void rejectsOverrunningUcode() {
    auto r = makeRom(3);
    put32(r, SEC_AT + 0x300 + 20, 0x7FFFFFFF);
    RomLayout l;
    walkRom(r.data(), (u32)r.size(), l);
    FwsecInfo f = findFwsec(r.data(), (u32)r.size(), l);
    assert(!f.found && f.problem);
}

static void rejectsMissingProductionEntry() {
    auto r = makeRom(3);
    r[SEC_AT + 0x90 + 10] = 0x05;
    RomLayout l;
    walkRom(r.data(), (u32)r.size(), l);
    assert(!findFwsec(r.data(), (u32)r.size(), l).found);
}

// Тот же образ, но с настоящей раскладкой кода: подписи, DMAP и буфер команды.
static std::vector<u8> makePlanRom() {
    auto r = makeRom(3);
    constexpr u32 D = SEC_AT + 0x300, IMEM = 0x80, DMEM = 0x280;
    put32(r, D + 8, 0x100);         // PKC в DMEM
    put32(r, D + 12, 0x60);         // таблица интерфейсов в DMEM
    put32(r, D + 20, IMEM);
    put32(r, D + 32, DMEM);
    put16(r, D + 36, 0x400);
    r[D + 38] = 9; r[D + 39] = 2;
    put16(r, D + 40, 3);
    put16(r, D + 2, 44 + 2 * 384);
    return r;
}

static void patchCode(std::vector<u8>& r, u32 descSize) {
    u32 code = SEC_AT + 0x300 + descSize, dmem = code + 0x80, t = dmem + 0x60;
    r[t] = 1; r[t + 1] = 4; r[t + 2] = 8; r[t + 3] = 2;
    put32(r, t + 4, 5);
    put32(r, t + 12, 4); put32(r, t + 16, 0x80);
    memcpy(&r[dmem + 0x80], "DMAP", 4);
    put32(r, dmem + 0x88, 0);
    put32(r, dmem + 0x8C, 0x40);
}

static FwsecPlan plan(u32 fuse, std::vector<u8>& r) {
    RomLayout l;
    walkRom(r.data(), (u32)r.size(), l);
    FwsecInfo f = findFwsec(r.data(), (u32)r.size(), l);
    return planFwsec(r.data(), (u32)r.size(), f, fuse, 0x200000000ull, 0x1FFF00000ull);
}

static void plansFrtsLikeNova() {
    auto r = makePlanRom();
    r.resize(r.size() + 0x800);
    patchCode(r, 44 + 2 * 384);
    FwsecPlan p = plan(0x1, r);
    assert(p.ok && !p.problem);
    assert(p.fuseVersion == 1 && p.signatureIndex == 1);
    assert(p.signatureRomOffset == SEC_AT + 0x300 + 44 + 384);
    assert(p.signaturePatch == 0x80 + 0x100);
    assert(p.mapperOffset == 0x80 + 0x80 && p.commandOffset == 0x80 && p.commandSize == 0x40);
    assert(p.vgaBase == 0x1FFF00000ull && p.frtsAddr == 0x1FFE00000ull && p.frtsSize == 0x100000);
}

static void fuseZeroPicksFirstSignature() {
    auto r = makePlanRom();
    r.resize(r.size() + 0x800);
    patchCode(r, 44 + 2 * 384);
    FwsecPlan p = plan(0, r);
    assert(p.ok && p.fuseVersion == 0 && p.signatureIndex == 0);
}

static void refusesUnsignedVersion() {
    auto r = makePlanRom();
    r.resize(r.size() + 0x800);
    patchCode(r, 44 + 2 * 384);
    FwsecPlan p = plan(0x3, r);
    assert(!p.ok && p.problem);
}

static void refusesCommandInsideSignature() {
    auto r = makePlanRom();
    r.resize(r.size() + 0x800);
    patchCode(r, 44 + 2 * 384);
    put32(r, SEC_AT + 0x300 + 44 + 2 * 384 + 0x80 + 0x88, 0x100);
    assert(!plan(1, r).ok);
}

static void refusesMissingMapper() {
    auto r = makePlanRom();
    r.resize(r.size() + 0x800);
    assert(!plan(1, r).ok);
}

static void buildsPatchedImage() {
    auto r = makePlanRom();
    r.resize(r.size() + 0x800);
    patchCode(r, 44 + 2 * 384);
    RomLayout l;
    walkRom(r.data(), (u32)r.size(), l);
    FwsecInfo f = findFwsec(r.data(), (u32)r.size(), l);
    FwsecPlan p = planFwsec(r.data(), (u32)r.size(), f, 1, 0x200000000ull, 0x1FFF00000ull);
    assert(p.ok);
    for (u32 i = 0; i < 384; ++i) r[p.signatureRomOffset + i] = (u8)(i * 7 + 3);
    std::vector<u8> out(f.imemSize + f.dmemSize);
    buildFwsecImage(r.data(), f, p, out.data());
    auto word = [&](u32 at) { return (u32)out[at] | out[at + 1] << 8 | out[at + 2] << 16 | (u32)out[at + 3] << 24; };
    for (u32 i = 0; i < 384; ++i) assert(out[p.signaturePatch + i] == (u8)(i * 7 + 3));
    assert(word(p.mapperOffset + 44) == 0x15);
    u32 c = p.commandOffset;
    assert(word(c) == 1 && word(c + 4) == 24 && word(c + 8) == 0 && word(c + 16) == 0 && word(c + 20) == 2);
    assert(word(c + 24) == 1 && word(c + 28) == 20);
    assert(word(c + 32) == 0x1FFE00 && word(c + 36) == 0x100 && word(c + 40) == 2);
}

int main() {
    buildsPatchedImage();
    refusesCommandInsideSignature();
    plansFrtsLikeNova(); fuseZeroPicksFirstSignature(); refusesUnsignedVersion(); refusesMissingMapper();
    walksImagesByNpde(); asksForMoreWhenCut(); stopsOnGarbage(); findsFwsecPastEfi();
    readsOlderDescriptor(); rejectsOverrunningUcode(); rejectsMissingProductionEntry();
    puts("тест разбора VBIOS пройден");
}
