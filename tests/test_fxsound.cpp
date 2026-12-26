// ЫвакОС - звуки эффектов закрытия (audio/fxsound.hpp): каждый звук слышен, не упирается
// в потолок, к концу затихает, а одно и то же зерно даёт одно и то же.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "audio/fxsound.hpp"

using namespace yvak;
using namespace yvak::audio::fxsound;

static void eachSoundIsAudibleAndEnds() {
    for (int k = 0; k < KIND_COUNT; ++k) {
        u32 n = frames(k);
        std::vector<i16> out(2 * n);
        std::vector<i32> acc(2 * n);
        assert(render(k, out.data(), acc.data(), 7));
        long long loud = 0; int peak = 0;
        for (u32 i = 0; i < 2 * n; ++i) { int a = std::abs((int)out[i]); peak = a > peak ? a : peak; loud += a; }
        assert(peak > 6000 && peak <= 32000);
        assert(loud / (long long)(2 * n) > 150);
        // последние 5% заметно тише среднего
        long long tail = 0; u32 from = n * 95 / 100;
        for (u32 i = 2 * from; i < 2 * n; ++i) tail += std::abs((int)out[i]);
        assert(tail / (long long)(2 * (n - from)) < loud / (long long)(2 * n));
        std::vector<i16> again(2 * n);
        render(k, again.data(), acc.data(), 7);
        assert(again == out);
    }
}

static void sineShape() {
    assert(std::abs(detail::sine(0)) < 64);
    assert(detail::sine(0x40000000u) > 32000);
    assert(detail::sine(0xC0000000u) < -32000);
}

int main() {
    sineShape();
    eachSoundIsAudibleAndEnds();
    std::puts("test_fxsound: ok");
}
