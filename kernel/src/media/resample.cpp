// ЫвакОС - пересчёт частоты. См. resample.hpp.
#include "resample.hpp"
#include "../ai/mathf.hpp"
#include "../lib/string.h"

namespace yvak::media {
using namespace yvak;

namespace {
double besselI0(double x) {
    double sum = 1, term = 1, q = x * x / 4;
    for (int k = 1; k < 40; ++k) {
        term *= q / ((double)k * k);
        sum += term;
        if (term < sum * 1e-12) break;
    }
    return sum;
}

double sinPi(double x) {
    float s, c;
    ai::sincosf_((float)(x * 3.14159265358979323846), s, c);
    return s;
}
}

void Resampler::buildTable() {
    int stretch = (int)((from_ + to_ - 1) / to_);
    if (stretch < 1) stretch = 1;
    taps_ = 48 * stretch;
    if (taps_ > MAX_TAPS) taps_ = MAX_TAPS;
    half_ = taps_ / 2;
    double ratio = from_ > to_ ? (double)to_ / from_ : 1.0;
    double fc = 0.5 * ratio * 0.90 + 0.5 * ratio * 0.10 * 0.5;
    const double beta = 8.0;
    double i0b = besselI0(beta);
    for (int p = 0; p <= PHASES; ++p) {
        double frac = (double)p / PHASES;
        i32* row = coef_ + p * MAX_TAPS;
        double h[MAX_TAPS];
        double sum = 0;
        for (int k = 0; k < taps_; ++k) {
            double x = (double)(k - half_ + 1) - frac;
            double s = x == 0 ? 2 * fc : sinPi(2 * fc * x) / (3.14159265358979323846 * x);
            double w = x / half_;
            double win = w * w < 1 ? besselI0(beta * ai::sqrtf_((float)(1 - w * w))) / i0b : 0;
            h[k] = s * win;
            sum += h[k];
        }

        i32 tot = 0; int best = 0;
        for (int k = 0; k < taps_; ++k) {
            double v = h[k] / sum * (double)(1 << 22);
            row[k] = (i32)(v < 0 ? v - 0.5 : v + 0.5);
            tot += row[k];
            if (h[k] > h[best]) best = k;
        }
        row[best] += (1 << 22) - tot;
    }
    tableFrom_ = from_; tableTo_ = to_;
}

void Resampler::reset(u32 from, u32 to) {
    from_ = from ? from : 48000;
    to_ = to ? to : 48000;
    step_ = ((u64)from_ << 32) / to_;

    if (from_ == to_) { have_ = 0; pos_ = 0; return; }
    if (tableFrom_ != from_ || tableTo_ != to_) buildTable();

    have_ = half_ - 1;
    memset(buf_, 0, (u64)have_ * 2 * sizeof(i16));
    pos_ = (u64)(half_ - 1) << 32;
}

int Resampler::process(const i16* in, int n, i16* out, int maxOut) {
    if (from_ == to_) {
        if (n > maxOut) n = maxOut;
        memcpy(out, in, (u64)n * 2 * sizeof(i16));
        return n;
    }
    if (n > MAX_IN) n = MAX_IN;
    int cap = MAX_IN + MAX_TAPS + 8;
    if (have_ + n > cap) n = cap - have_;
    memcpy(buf_ + have_ * 2, in, (u64)n * 2 * sizeof(i16));
    have_ += n;
    int made = 0;
    while (made < maxOut) {
        int i = (int)(pos_ >> 32);
        if (i + half_ >= have_) break;
        u32 f = (u32)pos_;
        int ph = (int)(f >> 24);
        i32 t = (i32)((f >> 9) & 0x7FFF);
        const i32* a = coef_ + ph * MAX_TAPS;
        const i32* b = a + MAX_TAPS;
        const i16* x = buf_ + (i - half_ + 1) * 2;
        i64 L = 0, R = 0;
        for (int k = 0; k < taps_; ++k) {
            i64 c = a[k] + (((i64)(b[k] - a[k]) * t) >> 15);
            L += x[k * 2] * c;
            R += x[k * 2 + 1] * c;
        }
        i64 l = (L + (1 << 21)) >> 22, r = (R + (1 << 21)) >> 22;
        out[made * 2] = (i16)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
        out[made * 2 + 1] = (i16)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
        ++made;
        pos_ += step_;
    }

    int keep = (int)(pos_ >> 32) - (half_ - 1);
    if (keep > have_) keep = have_;
    if (keep > 0) {
        memmove(buf_, buf_ + keep * 2, (u64)(have_ - keep) * 2 * sizeof(i16));
        have_ -= keep;
        pos_ -= (u64)keep << 32;
    }
    return made;
}
}
