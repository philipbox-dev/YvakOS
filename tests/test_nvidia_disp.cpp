// ЫвакОС - тайминги, методы дисплея, RAMHT и LUT.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include "drivers/nvidia_disp_hw.hpp"

using namespace yvak;
using namespace yvak::nvidia;

// 2560x1440@60 с полками CVT-RB: 241.5 МГц, 160/48/32, 41/3/5.
static std::vector<u8> dtd1440() {
    return { 0x56, 0x5E, 0x00, 0xA0, 0xA0, 0xA0, 0x29, 0x50, 0x30, 0x20, 0x35, 0x00,
             0x00, 0x00, 0x00, 0x00, 0x00, 0x1A };
}

static void parsesDetailedTiming() {
    DisplayTiming t = parseEdidTiming(dtd1440().data());
    assert(t.valid && t.hz == 241500000 && t.width == 2560 && t.height == 1440);
    assert(t.hBlank == 160 && t.hFront == 48 && t.hSync == 32);
    assert(t.vBlank == 41 && t.vFront == 3 && t.vSync == 5);
    assert(t.vsyncNegative && !t.hsyncNegative);
    u8 name[18] = {};
    assert(!parseEdidTiming(name).valid);
}

static void headTimingMatchesNouveauBias() {
    DisplayTiming t = parseEdidTiming(dtd1440().data());
    HeadSetup h = headFromTiming(1, 0x800, t);
    assert(h.rasterSize == packPair(2720, 1481));
    assert(h.syncEnd == packPair(31, 4));
    assert(h.blankEnd == packPair(111, 37));
    assert(h.blankStart == packPair(2671, 1477));
    assert(h.hz == 241500000 && h.hzMax == h.hz && h.viewIn == packPair(2560, 1440) && h.blank2 == 1);
    assert((h.resource & 0xF0) == 0x40 && (h.resource & 8) && !(h.resource & 4) && (h.resource >> 26) == 0x3F);
}

static void picksFastestThatFitsTmds() {
    std::vector<u8> e(128);
    auto fast = dtd1440();
    fast[0] = 0x10; fast[1] = 0xBC; // 481 МГц, не пройдёт
    memcpy(&e[54], fast.data(), 18);
    auto slow = dtd1440();
    memcpy(&e[72], slow.data(), 18);
    DisplayTiming t = pickTiming(e.data());
    assert(t.valid && t.hz == 241500000);
}

static void fallsBackToReducedTiming() {
    std::vector<u8> e(128);
    auto fast = dtd1440();
    fast[0] = 0x10; fast[1] = 0xBC;
    memcpy(&e[54], fast.data(), 18);
    DisplayTiming t = pickTiming(e.data());
    assert(t.valid && t.width == 2560 && t.height == 1440 && t.hz <= MAX_TMDS_HZ && t.hz > 230000000);
    assert(t.vBlank > 40 && t.vBlank < 45 && t.vsyncNegative && !t.hsyncNegative);
    std::vector<u8> none(128);
    assert(!pickTiming(none.data()).valid);
}

// MateView 3840x2560 по DP: режим быстрее HDMI 1.4 должен браться как есть.
static void displayPortTakesFastModes() {
    std::vector<u8> e(128);
    auto fast = dtd1440();
    fast[0] = 0x10; fast[1] = 0xBC; // 481 МГц
    memcpy(&e[54], fast.data(), 18);
    DisplayTiming tmds = pickTiming(e.data());
    assert(tmds.valid && tmds.hz < 300000000);
    DisplayTiming dp = pickTiming(e.data(), dpMaxPixelHz(4, 0x14));
    assert(dp.valid && dp.hz == 481440000);
    // Две линии HBR (2,7 Гбит/с) это 180 МГц: 481 не влезает, остаётся 60 Гц с CVT-RB.
    DisplayTiming narrow = pickTiming(e.data(), dpMaxPixelHz(2, 0x0A));
    assert(!narrow.valid);
}

static void displayPortCapacity() {
    assert(dpMaxPixelHz(4, 0x14) == 720000000);
    assert(dpMaxPixelHz(4, 0x1E) == 1080000000);
    assert(dpMaxPixelHz(1, 0x06) == 54000000);
    assert(dpMaxPixelHz(0, 0x14) == 0);
}

static void explainsWhyOutputIsSkipped() {
    assert(!darkProblem(true, -1, true, true));
    assert(darkProblem(false, -1, true, true));
    assert(darkProblem(true, 0, true, true));
    assert(darkProblem(true, -1, false, false));
    assert(darkProblem(true, -1, true, false));
    assert(darkProblem(true, -1, false, true) != darkProblem(true, -1, true, false));
}

static void methodHeaderCountsOneWord() {
    u32 buf[8];
    DispPush p{ buf, 8 };
    pushMethod(p, 0x2064, 0xABCD);
    assert(buf[0] == 0x00042064 && buf[1] == 0xABCD && p.count == 2 && !p.overflow);
    u32 small[3];
    DispPush q{ small, 3 };
    pushMethod(q, 1, 1);
    pushMethod(q, 2, 2);
    assert(q.overflow && q.count == 2);
}

static u32 valueOf(const u32* d, u32 count, u32 method) {
    for (u32 i = 0; i + 1 < count; i += 2) if ((d[i] & 0xFFFF) == method) return d[i + 1];
    assert(!"метода нет");
    return 0;
}

static void headMethodsUseHeadStep() {
    std::vector<u32> buf(128);
    DispPush p{ buf.data(), 128 };
    HeadSetup h = headFromTiming(1, 0x800, parseEdidTiming(dtd1440().data()));
    h.olut = 0x40020000;
    pushHead(p, h);
    assert(valueOf(buf.data(), p.count, 0x2464) == packPair(2720, 1481));
    assert(valueOf(buf.data(), p.count, 0x2420) == 0x800);
    // Два тапа и в обещании USAGE, и в самом масштабировании: иначе карта видит разнобой.
    assert(valueOf(buf.data(), p.count, 0x2414) == 0x11);
    // LUT уходит вторым обновлением: первое не должно его трогать.
    for (u32 i = 0; i + 1 < p.count; i += 2) {
        u32 method = buf[i] & 0xFFFF;
        assert(method < 0x2680 || method > 0x268C);
    }
    p.count = 0;
    pushHeadLut(p, h);
    assert(valueOf(buf.data(), p.count, 0x2688) == CTX_VRAM);
    assert(valueOf(buf.data(), p.count, 0x268C) == 0x400200);
    assert((valueOf(buf.data(), p.count, 0x2680) >> 8) == 1029);
}

static void coreUpdateInterlocksWindows() {
    std::vector<u32> buf(32);
    DispPush p{ buf.data(), 32 };
    pushCoreUpdate(p, 5, 0x40);
    assert(buf[1] == 0x1040 && valueOf(buf.data(), p.count, 0x21C) == 5 && valueOf(buf.data(), p.count, 0x200) == 1);
    assert(buf[p.count - 2] == 0x0004020C && buf[p.count - 1] == 0);
}

static void windowMethods() {
    std::vector<u32> buf(128);
    DispPush p{ buf.data(), 128 };
    WindowSetup w;
    w.windowMask = 5; w.width = 2560; w.height = 1440; w.pitch = 10240;
    w.outWidth = 2560; w.outHeight = 1440; w.offset = 0x41000000; w.ilut = 0x40024000;
    pushWindow(p, w);
    assert(!p.overflow);
    assert(valueOf(buf.data(), p.count, 0x230) == 160 && valueOf(buf.data(), p.count, 0x260) == 0x410000);
    assert(valueOf(buf.data(), p.count, 0x22C) == 0xCF && valueOf(buf.data(), p.count, 0x240) == CTX_FB);
    // У C67E нет MEMORY_LAYOUT: значение 0x10 карта отвергла как INVALID_ARG.
    assert(valueOf(buf.data(), p.count, 0x228) == 0);
    // Второй слот ISO не наш: единица в нём дала UNRESOLVABLE_HANDLE на карте.
    for (u32 i = 0; i + 1 < p.count; i += 2) assert((buf[i] & 0xFFFF) != 0x244);
    assert(valueOf(buf.data(), p.count, 0x400) == 0x10000 && valueOf(buf.data(), p.count, 0x404) == 0);
    assert(valueOf(buf.data(), p.count, 0x414) == 0x10000 && valueOf(buf.data(), p.count, 0x428) == 0x10000);
    assert(valueOf(buf.data(), p.count, 0x2F4) == 0x4422);
    assert(buf[p.count - 2] == 0x00040200 && buf[p.count - 1] == 1);
}

static void hashesLikeNouveau() {
    assert(ramhtHash(0, 0xF0000000u) == 0x303);
    assert(ramhtHash(1, 0xF0000000u) == (0x303 ^ 0x40));
}

static void placesObjectsInRamht() {
    std::vector<u32> image(DISP_IMAGE_BYTES / 4);
    DispImage d{ image.data(), RAMHT_BYTES, 0xC1D00001u };
    assert(dispAddObject(d, 0, CTX_SYNC, CTXDMA_FLAGS_SYNC, 0x40010000, 0x40010FFF));
    u32 slot = ramhtHash(0, CTX_SYNC);
    assert(image[slot * 2] == CTX_SYNC);
    assert(image[slot * 2 + 1] == (1u | (RAMHT_BYTES << 9)));
    u32 at = RAMHT_BYTES / 4;
    assert(image[at] == 0x45 && image[at + 1] == 0x400100 && image[at + 3] == 0x40010F);
    assert(dispAddObject(d, 3, CTX_FB, CTXDMA_FLAGS_FB, 0, 0x1FFBFFFFFull));
    u32 fbSlot = ramhtHash(3, CTX_FB);
    assert(image[fbSlot * 2 + 1] >> 25 == 3);
    assert(image[at + 8] == 0x45 && image[at + 11] == 0x1FFBFFF && image[at + 12] == 0);
}

static void ramhtProbesPastCollisions() {
    std::vector<u32> image(DISP_IMAGE_BYTES / 4);
    DispImage d{ image.data(), RAMHT_BYTES, 1 };
    assert(dispAddObject(d, 0, 0x400, 5, 0, 0));
    assert(dispAddObject(d, 0, 0x100000, 5, 0, 0));
    u32 slot = ramhtHash(0, 0x400);
    assert(slot == ramhtHash(0, 0x100000));
    assert(image[slot * 2] == 0x400 && image[(slot + 1) * 2] == 0x100000);
}

static void refusesWhenImageFull() {
    std::vector<u32> image(DISP_IMAGE_BYTES / 4);
    DispImage d{ image.data(), RAMHT_BYTES, 1 };
    u32 n = 0;
    while (dispAddObject(d, 0, 0x1000 + n, 5, 0, 0)) ++n;
    assert(n == (DISP_IMAGE_BYTES - RAMHT_BYTES) / DISP_OBJECT_SIZE);
}

static void lutIsIdentity() {
    std::vector<u16> lut(LUT_BYTES / 2);
    fillLut(lut.data(), false);
    u32 first = LUT_HEADER / 2;
    assert(lut[0] == 0 && lut[first] == 0 && lut[first + 4] == 64 && lut[first + 1] == lut[first] && lut[first + 3] == 0);
    u32 last = first + (LUT_ENTRIES - 1) * 4;
    assert(lut[last] == 0xFFFF && lut[last + 4] == 0xFFFF && last + 8 == LUT_BYTES / 2);
    fillLut(lut.data(), true);
    assert(lut[first] == 0 && lut[last] == fixedToFloat16(0xFFFF));
}

static void floatMatchesNouveau() {
    assert(fixedToFloat16(0) == 0);
    assert(fixedToFloat16(0x8000) == ((14u << 10)));
    assert(fixedToFloat16(0xFFFF) == ((14u << 10) | 0x3FF));
    assert(fixedToFloat16(0x4000) == (13u << 10));
}

// Плоскости добавили объектов, а место под них осталось на 8: монитор перестал включаться.
static void everyChannelObjectFits() {
    std::vector<u32> image(DISP_IMAGE_BYTES / 4);
    DispImage d{ image.data(), RAMHT_BYTES, 1 };
    assert(dispAddObject(d, 0, CTX_SYNC, CTXDMA_FLAGS_SYNC, 0, 0xFFF));
    assert(dispAddObject(d, 0, CTX_VRAM, CTXDMA_FLAGS_SYNC, 0, 0xFFFF));
    for (u32 window : { 0u, 2u, 1u, 3u }) {
        assert(dispAddObject(d, 1 + window, CTX_VRAM, CTXDMA_FLAGS_SYNC, 0, 0xFFFF));
        assert(dispAddObject(d, 1 + window, CTX_FB, CTXDMA_FLAGS_FB, 0, 0xFFFF));
        assert(dispAddObject(d, 1 + window, CTX_SYNC, CTXDMA_FLAGS_SYNC, 0, 0xFFF));
    }
}

int main() {
    everyChannelObjectFits();
    parsesDetailedTiming(); headTimingMatchesNouveauBias(); picksFastestThatFitsTmds();
    fallsBackToReducedTiming(); displayPortTakesFastModes(); displayPortCapacity(); explainsWhyOutputIsSkipped();
    methodHeaderCountsOneWord(); headMethodsUseHeadStep();
    coreUpdateInterlocksWindows(); windowMethods(); hashesLikeNouveau(); placesObjectsInRamht();
    ramhtProbesPastCollisions(); refusesWhenImageFull(); lutIsIdentity(); floatMatchesNouveau();
    puts("тест команд дисплея пройден");
}
