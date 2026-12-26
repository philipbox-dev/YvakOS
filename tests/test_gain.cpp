// ЫвакОС - шкала громкости как в PipeWire: проценты в кубе.
#include <cassert>
#include <cmath>
#include <cstdio>
#include "audio/gain.hpp"

using namespace yvak;
using namespace yvak::audio;

static double db(i64 g) { return 20 * std::log10((double)g / (1 << GAIN_SHIFT)); }

static void masterIsCubic() {
    assert(masterGain(0) == 0);
    assert(masterGain(100) == (i64(1) << GAIN_SHIFT));
    assert(std::fabs(db(masterGain(20)) - (-41.9)) < 0.2);   // как 20% в Linux
    assert(std::fabs(db(masterGain(50)) - (-18.1)) < 0.2);
    assert(masterGain(1) > 0);                               // 1% ещё не тишина
    for (int p = 1; p <= 100; ++p) assert(masterGain(p) > masterGain(p - 1));
    assert(masterGain(-5) == 0 && masterGain(200) == masterGain(MAX_VOLUME));
}

// "Громче 100%": до 150%, как в PulseAudio, кривая та же, 150% = +10,6 дБ.
static void boostAboveHundred() {
    assert(MAX_VOLUME == 150);
    for (int p = 101; p <= MAX_VOLUME; ++p) assert(masterGain(p) > masterGain(p - 1));
    assert(std::fabs(db(masterGain(150)) - 10.57) < 0.1);
    assert(streamGain(100, 150) == masterGain(150));
    assert(streamGain(150, 100) == streamGain(100, 100));   // поток выше 100% не поднять
    // Громкий отсчёт при усилении упирается в край, а не заворачивается в минус.
    assert(sat16(scaled(30000, masterGain(150))) == 32767);
    assert(sat16(scaled(-30000, masterGain(150))) == -32768);
    assert(sat16(1234) == 1234);
}

static void streamStacksOnMaster() {
    assert(streamGain(100, 100) == (i64(1) << GAIN_SHIFT));
    assert(streamGain(0, 100) == 0 && streamGain(100, 0) == 0);
    assert(streamGain(100, 20) == masterGain(20));
    assert(streamGain(50, 100) == (i64(1) << GAIN_SHIFT) / 4);
}

static void fullScaleSampleStaysInRange() {
    const i64 g = masterGain(100);
    assert(scaled(32767, g) == 32767 && scaled(-32768, g) == -32768);
    assert(scaled(32767, masterGain(20)) == 262);             // 32767 * 0.008
}

static void savedLinearVolumeKeepsLoudness() {
    assert(linearToPerceptual(0) == 0);
    assert(linearToPerceptual(100) == 100);
    assert(linearToPerceptual(3) == 32);                      // 0.32^3 = 0.0328 >= 0.03
    assert(linearToPerceptual(70) == 89);
    for (int p = 0; p <= 100; ++p) {
        int n = linearToPerceptual(p);
        assert(masterGain(n) * 100 >= (i64)p * (i64(1) << GAIN_SHIFT) - 100);
    }
}

int main() {
    masterIsCubic();
    boostAboveHundred();
    streamStacksOnMaster();
    fullScaleSampleStaysInRange();
    savedLinearVolumeKeepsLoudness();
    puts("test_gain: ok");
    return 0;
}
