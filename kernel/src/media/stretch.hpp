// ЫвакОС - скорость воспроизведения без смены высоты голоса (WSOLA). Звук режется на куски по
// 40 мс, следующий кусок берётся там, где он лучше всего совпадает с хвостом прошлого, и стык
// сводится перекрёстным затуханием. 48 кГц, стерео. Проверяет tests/test_video.cpp.
#pragma once
#include "../types.h"
#include "../lib/string.h"

namespace yvak::media {
class Stretcher {
public:
    static constexpr int OVER = 480, BODY = 1440, SEEK = 600;   // 10, 30 и 12,5 мс
    static constexpr int STEP = OVER + BODY;
    static constexpr int MAX_IN = 5760;
    static constexpr int MIN_PCT = 50, MAX_PCT = 200;

    void reset(int pct) {
        pct_ = pct < MIN_PCT ? MIN_PCT : pct > MAX_PCT ? MAX_PCT : pct;
        have_ = skip_ = 0; frac_ = 0; primed_ = false;
    }
    int percent() const { return pct_; }
    bool passthrough() const { return pct_ == 100; }
    // Сколько места надо на выходе, чтобы n входных кадров прошли целиком.
    int outFor(int n) const { return passthrough() ? n : (n + SEEK + STEP + OVER) * 100 / pct_ + STEP; }

    // n не больше MAX_IN.
    int process(const i16* in, int n, i16* out, int maxOut) {
        if (passthrough()) { if (n > maxOut) n = maxOut; memcpy(out, in, (u64)n * 4); return n; }
        if (skip_ && skip_ >= n) { skip_ -= n; return 0; }
        in += skip_ * 2; n -= skip_; skip_ = 0;
        if (n > CAP - have_) n = CAP - have_;
        memcpy(buf_ + have_ * 2, in, (u64)n * 4);
        have_ += n;
        int made = 0, pos = 0;
        while (have_ - pos >= SEEK + STEP + OVER && made + STEP <= maxOut) {
            const i16* p = buf_ + pos * 2;
            if (primed_) p += best(p) * 2;
            i16* o = out + made * 2;
            for (int i = 0; i < OVER * 2; ++i) {
                int k = i / 2;
                o[i] = primed_ ? (i16)((tail_[i] * (OVER - k) + p[i] * k) / OVER) : p[i];
            }
            memcpy(o + OVER * 2, p + OVER * 2, BODY * 4);
            memcpy(tail_, p + STEP * 2, OVER * 4);
            primed_ = true;
            made += STEP;
            frac_ += STEP * pct_;
            pos += frac_ / 100;
            frac_ %= 100;
            if (pos >= have_) { skip_ = pos - have_; pos = have_; break; }
        }
        have_ -= pos;
        memmove(buf_, buf_ + pos * 2, (u64)have_ * 4);
        return made;
    }

private:
    static constexpr int CAP = MAX_IN + SEEK + STEP + OVER;
    int pct_ = 100, have_ = 0, skip_ = 0, frac_ = 0;
    bool primed_ = false;
    i16 tail_[OVER * 2];
    i16 buf_[CAP * 2];

    double match(const i16* p) const {
        i64 cross = 0, power = 1;
        for (int i = 0; i < OVER * 2; i += 8) {
            int a = tail_[i] + tail_[i + 1], b = p[i] + p[i + 1];
            cross += (i64)a * b;
            power += (i64)b * b;
        }
        double c = (double)cross;
        return (c < 0 ? -c * c : c * c) / (double)power;
    }
    // Сначала грубо через 8 отсчётов, потом точно вокруг лучшего.
    int best(const i16* p) const {
        int at = 0;
        double top = match(p);
        for (int k = 8; k <= SEEK; k += 8) { double m = match(p + k * 2); if (m > top) { top = m; at = k; } }
        int from = at > 7 ? at - 7 : 0, to = at + 7 < SEEK ? at + 7 : SEEK;
        for (int k = from; k <= to; ++k) { double m = match(p + k * 2); if (m > top) { top = m; at = k; } }
        return at;
    }
};
}
