// ЫвакОС - пересчёт частоты в 48 кГц: многофазный фильтр (sinc с окном Кайзера).

#pragma once
#include "../types.h"

namespace yvak::media {
class Resampler {
public:
    static constexpr int MAX_IN = 4608;
    static constexpr int MAX_TAPS = 192;
    static constexpr int PHASES = 256;
    void reset(yvak::u32 fromRate, yvak::u32 toRate = 48000);
    bool passthrough() const { return from_ == to_; }

    int process(const yvak::i16* in, int n, yvak::i16* out, int maxOut);

    int outFor(int n) const { return (int)((yvak::u64)n * to_ / from_) + 4; }
private:
    yvak::u32 from_ = 48000, to_ = 48000;
    yvak::u64 step_ = 0, pos_ = 0;
    int taps_ = 0, half_ = 0;
    yvak::u32 tableFrom_ = 0, tableTo_ = 0;

    yvak::i32 coef_[(PHASES + 1) * MAX_TAPS];
    yvak::i16 buf_[(MAX_IN + MAX_TAPS + 8) * 2];
    int have_ = 0;
    void buildTable();
};
}
