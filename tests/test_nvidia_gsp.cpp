// ЫвакОС - раскладка видеопамяти для GSP на числах настоящей RTX 4060: 8188 МиБ,
// загрузчик 0x9000 байт, образ 570.144 размером 0x3c99000.
#include <cassert>
#include <cstdio>
#include <vector>
#include "drivers/nvidia_gsp.hpp"

using namespace yvak;
using namespace yvak::nvidia;

static constexpr u64 FB = 0x1FFC00000ull, VGA = 0x1FFB00000ull, BOOT = 0x9000, FW = 0x3C99000;

static void sizesHeapLikeNova() {
    assert(wprHeapSize(FB) == 127ull << 20);
    assert(wprHeapSize(1ull << 30) == 127ull << 20);
    assert(wprHeapSize(1ull << 42) == (280ull << 20) - 1);
}

static void placesEverythingTopDown() {
    FbLayout l = computeFbLayout(FB, VGA, BOOT, FW);
    assert(l.frts.start == 0x1FFA00000ull && l.frts.end == VGA);
    assert(l.boot.start == 0x1FF9F7000ull && l.boot.end == 0x1FFA00000ull);
    assert(l.elf.start == 0x1FBD50000ull && l.elf.size() == FW);
    assert(l.wprHeap.start == 0x1F3E00000ull && l.wprHeap.end == 0x1FBD00000ull);
    assert(l.wpr2.start == 0x1F3D00000ull && l.wpr2.end == VGA);
    assert(l.nonWprHeap.start == 0x1F3C00000ull && l.nonWprHeap.end == l.wpr2.start);
    assert(l.wprEnd == VGA && l.vga.size() == 1ull << 20);
}

static void partsDoNotOverlap() {
    FbLayout l = computeFbLayout(FB, VGA, BOOT, FW);
    assert(l.elf.end <= l.boot.start && l.boot.end <= l.frts.start && l.frts.end <= l.vga.start);
    assert(l.wprHeap.end <= l.elf.start && l.wpr2.start + WPR_META_SIZE <= l.wprHeap.start);
}

static void countsRadixPages() {
    Radix3Sizes s = radix3Sizes(FW);
    assert(s.dataPages == 0x3C99 && s.level2Pages == 31 && s.level1Pages == 1);
    assert(radix3Sizes(GSP_PAGE).dataPages == 1 && radix3Sizes(GSP_PAGE + 1).dataPages == 2);
}

static void fillsPageList() {
    std::vector<u64> t(3);
    fillPageList(t.data(), 3, 0x10000);
    assert(t[0] == 0x10000 && t[1] == 0x11000 && t[2] == 0x12000);
}

static u64 field(const u8* p, int at) {
    u64 v = 0;
    for (int i = 0; i < 8; ++i) v |= (u64)p[at + i] << (i * 8);
    return v;
}

static void buildsWprMeta() {
    FbLayout l = computeFbLayout(FB, VGA, BOOT, FW);
    WprMetaParams p;
    p.radix3Phys = 0x1000; p.firmwareSize = FW; p.bootloaderPhys = 0x2000; p.bootloaderSize = BOOT;
    p.codeOffset = 0x4800; p.dataOffset = 0x800; p.manifestOffset = 0;
    p.signaturePhys = 0x3000; p.signatureSize = 0x1000;
    u8 m[WPR_META_SIZE];
    buildWprMeta(m, p, l);
    assert((i64)field(m, 0) == -2577556379034558285ll && field(m, 8) == 1);
    assert(field(m, 16) == 0x1000 && field(m, 24) == FW && field(m, 32) == 0x2000 && field(m, 40) == BOOT);
    assert(field(m, 48) == 0x4800 && field(m, 56) == 0x800 && field(m, 64) == 0);
    assert(field(m, 72) == 0x3000 && field(m, 80) == 0x1000);
    assert(field(m, 88) == l.nonWprHeap.start && field(m, 96) == l.nonWprHeap.start && field(m, 104) == 1ull << 20);
    assert(field(m, 112) == l.wpr2.start && field(m, 120) == l.wprHeap.start && field(m, 128) == l.wprHeap.size());
    assert(field(m, 136) == l.elf.start && field(m, 144) == l.boot.start);
    assert(field(m, 152) == l.frts.start && field(m, 160) == 1ull << 20);
    assert(field(m, 168) == VGA && field(m, 176) == FB && field(m, 184) == VGA && field(m, 192) == 1ull << 20);
    assert(field(m, 200) == 0 && field(m, 240) == 0 && field(m, 248) == 0);
}

int main() {
    sizesHeapLikeNova(); placesEverythingTopDown(); partsDoNotOverlap();
    countsRadixPages(); fillsPageList(); buildsWprMeta();
    puts("тест раскладки GSP пройден");
}
