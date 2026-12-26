// ЫвакОС - обработка общего выхода: эквалайзер на 10 полос, ширина стерео, моно и
// реверберация. Работает на сумме микшера (i32, отсчёты сдвинуты на q бит) до лимитера.
// Коэффициенты считаются в double (dsp_design.hpp, только там, где есть SSE) при смене
// настроек, сами фильтры идут в целых: файлы audio/ собираются без плавающей точки.
// Проверяет test_dsp на хосте.
#pragma once
#include "../types.h"

namespace yvak::audio::dsp {
constexpr int BANDS = 10;
constexpr int BAND_HZ[BANDS] = { 31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 };
constexpr int MAX_DB = 12;

struct Params {
    bool eq = false;
    int gainDb[BANDS] = {};     // -12..+12
    bool mono = false;
    int width = 100;            // ширина стерео, 0..200 %
    int reverb = 0;             // доля отражений, 0..100 %
    int room = 1;               // 0 малая, 1 средняя, 2 зал
};

constexpr int CQ = 28;                  // коэффициенты биквадов в Q28

struct Biquad {
    i64 b0 = 1ll << CQ, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    bool flat = true;
};

class Processor {
public:
    Processor() = default;

    // Из любого потока: применится в начале следующего process(). coef - полосы,
    // посчитанные design() для тех же p.gainDb (при p.eq == false не нужны).
    void set(const Params& p, const Biquad* coef) {
        next_ = p;
        for (int b = 0; b < BANDS; ++b) nextF_[b] = coef ? coef[b] : Biquad{};
        pending_ = true;
    }
    const Params& params() const { return cur_; }

    // acc: стерео, чередование L R, frames кадров.
    void process(i32* acc, u32 frames) {
        if (pending_) { pending_ = false; apply(next_); }
        if (!active_) return;
        for (u32 k = 0; k < frames; ++k) {
            i32 l = acc[k * 2], r = acc[k * 2 + 1];
            if (cur_.eq) {
                for (int b = 0; b < BANDS; ++b) {
                    if (f_[b].flat) continue;
                    l = run(f_[b], st_[b][0], l);
                    r = run(f_[b], st_[b][1], r);
                }
            }
            if (cur_.mono || cur_.width != 100) {
                i64 mid = ((i64)l + r) / 2, side = ((i64)l - r) / 2;
                side = cur_.mono ? 0 : side * cur_.width / 100;
                l = sat(mid + side); r = sat(mid - side);
            }
            if (cur_.reverb > 0) {
                i32 in = (i32)(((i64)l + r) >> 2);    // половина моно-суммы: запас по уровню
                i32 wl = 0, wr = 0;
                for (int c = 0; c < COMBS; ++c) { wl += comb(c, 0, in); wr += comb(c, 1, in); }
                for (int a = 0; a < APS; ++a) { wl = allpass(a, 0, wl); wr = allpass(a, 1, wr); }
                l = sat((i64)l + (i64)wl * cur_.reverb / 100);
                r = sat((i64)r + (i64)wr * cur_.reverb / 100);
            }
            acc[k * 2] = l; acc[k * 2 + 1] = r;
        }
    }

private:
    static constexpr int COMBS = 4, APS = 2;
    static constexpr int COMB_LEN[COMBS] = { 1215, 1293, 1390, 1476 };   // Freeverb, 48 кГц
    static constexpr int AP_LEN[APS] = { 605, 480 };
    static constexpr int SPREAD = 25;                                    // правый канал длиннее
    static constexpr int MAXC = 1476 + SPREAD, MAXA = 605 + SPREAD;

    struct St { i32 x1 = 0, x2 = 0, y1 = 0, y2 = 0; };

    static i32 sat(i64 v) { return (i32)(v > 0x3FFFFFFF ? 0x3FFFFFFF : v < -0x3FFFFFFF ? -0x3FFFFFFF : v); }

    static i32 run(const Biquad& f, St& s, i32 x) {
        i64 y = f.b0 * x + f.b1 * s.x1 + f.b2 * s.x2 - f.a1 * s.y1 - f.a2 * s.y2;
        i32 o = sat(y >> CQ);
        s.x2 = s.x1; s.x1 = x; s.y2 = s.y1; s.y1 = o;
        return o;
    }

    i32 comb(int c, int ch, i32 in) {
        i32* buf = combBuf_[c][ch];
        int len = COMB_LEN[c] + (ch ? SPREAD : 0);
        int& pos = combPos_[c][ch];
        i32 out = buf[pos];
        // Затухание верхов в петле (damp) и обратная связь (feedback) в Q15.
        combLp_[c][ch] = (i32)(((i64)out * (32768 - damp_) + (i64)combLp_[c][ch] * damp_) >> 15);
        buf[pos] = sat(in + ((i64)combLp_[c][ch] * feedback_ >> 15));
        if (++pos >= len) pos = 0;
        return out;
    }

    i32 allpass(int a, int ch, i32 in) {
        i32* buf = apBuf_[a][ch];
        int len = AP_LEN[a] + (ch ? SPREAD : 0);
        int& pos = apPos_[a][ch];
        i32 b = buf[pos];
        buf[pos] = sat(in + (b >> 1));
        if (++pos >= len) pos = 0;
        return sat((i64)b - in);
    }

    void apply(const Params& p) {
        bool hadReverb = cur_.reverb > 0;
        cur_ = p;
        if (cur_.width < 0) cur_.width = 0;
        if (cur_.width > 200) cur_.width = 200;
        if (cur_.reverb < 0) cur_.reverb = 0;
        if (cur_.reverb > 100) cur_.reverb = 100;
        for (int b = 0; b < BANDS; ++b) {
            Biquad nf = p.eq ? nextF_[b] : Biquad{};
            // Состояние сбрасываем только у полос, которые включились заново.
            if (f_[b].flat && !nf.flat) st_[b][0] = st_[b][1] = St{};
            f_[b] = nf;
        }
        static const int FB[3] = { 25000, 27500, 29500 };   // 0.76, 0.84, 0.90
        static const int DAMP[3] = { 13000, 9800, 6500 };
        int room = cur_.room < 0 ? 0 : cur_.room > 2 ? 2 : cur_.room;
        feedback_ = FB[room]; damp_ = DAMP[room];
        if (cur_.reverb > 0 && !hadReverb) clearReverb();
        active_ = cur_.eq || cur_.mono || cur_.width != 100 || cur_.reverb > 0;
    }

    void clearReverb() {
        for (auto& c : combBuf_) for (auto& ch : c) for (i32& v : ch) v = 0;
        for (auto& a : apBuf_) for (auto& ch : a) for (i32& v : ch) v = 0;
        for (auto& c : combLp_) for (i32& v : c) v = 0;
    }

    Params cur_, next_;
    Biquad nextF_[BANDS];
    volatile bool pending_ = false;
    bool active_ = false;
    Biquad f_[BANDS];
    St st_[BANDS][2];
    i32 combBuf_[COMBS][2][MAXC] = {};
    i32 apBuf_[APS][2][MAXA] = {};
    int combPos_[COMBS][2] = {}, apPos_[APS][2] = {};
    i32 combLp_[COMBS][2] = {};
    int feedback_ = 27500, damp_ = 9800;
};

// Готовые настройки эквалайзера: номера хранятся в snd.eq.preset, новые только в конец.
constexpr int PRESETS = 7;
constexpr const char* PRESET_NAMES[PRESETS] = { "Свой", "Ровно", "Бас", "Голос", "Рок", "Классика", "Электроника" };
constexpr int PRESET_DB[PRESETS][BANDS] = {
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { 7, 6, 5, 3, 1, 0, 0, 0, 0, 0 },
    { -4, -3, -1, 1, 3, 4, 4, 3, 1, -1 },
    { 5, 4, 3, 1, -1, -1, 1, 3, 4, 5 },
    { 3, 2, 1, 0, 0, 0, -1, 1, 2, 3 },
    { 6, 5, 2, 0, -2, 0, 1, 2, 5, 6 },
};
}
