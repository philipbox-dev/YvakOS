// ЫвакОС - звук видео с выбранной скоростью: поток микшера и Stretcher перед ним.
#pragma once
#include "../audio/audio.hpp"
#include "stretch.hpp"

namespace yvak::media {
class SpeedVoice {
public:
    bool open(const char* name) { return voice_.open(name); }
    void close() { voice_.close(); }
    void pause(bool p) { voice_.pause(p); }
    void flush() { voice_.flush(); st_.reset(st_.percent()); }
    void speed(int pct) { st_.reset(pct); }
    // Войдут ли ещё n кадров 48 кГц, какой бы длины они ни стали.
    bool room(int n) const { return voice_.space() >= (u32)st_.outFor(n); }
    void write(const i16* in, int n) {
        if (st_.passthrough()) { voice_.write(in, (u32)n); return; }
        i16 out[Stretcher::STEP * 2 * 2];
        for (int k = st_.process(in, n, out, Stretcher::STEP * 2); k > 0; k = st_.process(in, 0, out, Stretcher::STEP * 2)) voice_.write(out, (u32)k);
    }
private:
    audio::Voice voice_;
    Stretcher st_;
};
}
