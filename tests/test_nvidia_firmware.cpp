// ЫвакОС - разбор файлов прошивки GSP. Если передать папку с настоящими файлами 570.144,
// тест проверит и их, но в репозитории их нет: это прошивка NVIDIA.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "drivers/nvidia_firmware.hpp"

using namespace yvak;
using namespace yvak::nvidia;

static void put32(std::vector<u8>& r, u32 at, u32 v) {
    for (int i = 0; i < 4; ++i) r[at + i] = (u8)(v >> (i * 8));
}

static std::vector<u8> makeBooter() {
    std::vector<u8> r(0x2000);
    put32(r, 0, 0x10DE); put32(r, 12, 0x18); put32(r, 16, 0x400); put32(r, 20, 0x1000);
    u32 h = 0x18;
    put32(r, h, 0x100); put32(r, h + 4, 0x300);
    put32(r, h + 8, 0x60); put32(r, h + 12, 0x64); put32(r, h + 16, 0x68);
    put32(r, h + 24, 0x74); put32(r, h + 28, 0x78);
    put32(r, 0x60, 0x810); put32(r, 0x64, 0);
    put32(r, 0x68, 1); put32(r, 0x6C, 1); put32(r, 0x70, 3);
    put32(r, 0x74, 2);
    put32(r, 0x78 + 8, 0x800); put32(r, 0x78 + 12, 0x400);
    put32(r, 0x78 + 20, 0x100); put32(r, 0x78 + 24, 0x700);
    return r;
}

static void readsBooter() {
    auto r = makeBooter();
    BooterInfo b = parseBooter(r.data(), r.size());
    assert(!b.problem && b.signatureCount == 2 && b.signatureSize == 0x180 && b.signatureOffset == 0x100);
    assert(b.patchLocation == 0x810 && b.pkcDataOffset == 0x10);
    assert(b.engineMask == 1 && b.ucodeId == 3 && b.imemOffset == 0x100 && b.dmemSize == 0x400);
}

static void picksBooterSignature() {
    auto r = makeBooter();
    BooterInfo b = parseBooter(r.data(), r.size());
    assert(booterSignatureIndex(b, 0) == 1);
    assert(booterSignatureIndex(b, 1) == 0);
    assert(booterSignatureIndex(b, 2) == -1);
}

static void rejectsDamagedFiles() {
    auto r = makeBooter();
    put32(r, 0, 0x1234);
    assert(parseBooter(r.data(), r.size()).problem);
    r = makeBooter();
    put32(r, 0x74, 0);
    assert(parseBooter(r.data(), r.size()).problem);
    r = makeBooter();
    put32(r, 0x60, 0x100);
    assert(parseBooter(r.data(), r.size()).problem);
    assert(parseBooter(r.data(), 8).problem);
    assert(!findElfSection(r.data(), r.size(), ".fwimage").found);
}

static std::vector<u8> slurp(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    assert(f);
    fseek(f, 0, SEEK_END);
    std::vector<u8> r((size_t)ftell(f));
    fseek(f, 0, SEEK_SET);
    assert(fread(r.data(), 1, r.size(), f) == r.size());
    fclose(f);
    return r;
}

static void checksRealFiles(const std::string& dir) {
    auto load = slurp(dir + "/booter_load-570.144.bin");
    BooterInfo b = parseBooter(load.data(), load.size());
    assert(!b.problem && b.signatureCount == 2 && b.signatureSize == 0x180 && b.ucodeId == 3);
    assert(b.pkcDataOffset == 0x10 && b.imemOffset == 0x100 && b.imemSize == 0x7D00 && b.dmemSize == 0x6000);
    auto boot = slurp(dir + "/bootloader-570.144.bin");
    RiscvInfo v = parseBootloader(boot.data(), boot.size());
    assert(!v.problem && v.manifestOffset == 0 && v.manifestSize == 0x800 && v.monitorCodeOffset == 0x4800);
    auto gsp = slurp(dir + "/gsp-570.144.bin");
    assert(findElfSection(gsp.data(), gsp.size(), ".fwimage").size == 0x3C99000);
    assert(findElfSection(gsp.data(), gsp.size(), ".fwsignature_ad10x").size == 0x1000);
    assert(!findElfSection(gsp.data(), gsp.size(), ".fwsignature").found);
    puts("настоящие файлы 570.144 разобраны");
}

int main(int argc, char** argv) {
    readsBooter(); picksBooterSignature(); rejectsDamagedFiles();
    if (argc > 1) checksRealFiles(argv[1]);
    puts("тест файлов прошивки GSP пройден");
}
