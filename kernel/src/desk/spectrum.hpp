// ЫвакОС - спектр музыки для рисования: Audias и плеер текстовой сборки.
#pragma once
#include "../audio/audio.hpp"
#include "../ai/mathf.hpp"

namespace yvak::desk {
inline constexpr int FFT_N = 1024, BANDS = 32;
struct Spectrum {
    float cosT[FFT_N / 2], sinT[FFT_N / 2], win[FFT_N];
    float re[FFT_N], im[FFT_N];
    float level[BANDS], peak[BANDS];
    int lo[BANDS], hi[BANDS];
    bool init = false;
    void setup() {
        for (int i = 0; i < FFT_N / 2; ++i) { float s, c; ai::sincosf_(-6.2831853f * i / FFT_N, s, c); cosT[i] = c; sinT[i] = s; }
        for (int i = 0; i < FFT_N; ++i) { float s, c; ai::sincosf_(6.2831853f * i / (FFT_N - 1), s, c); win[i] = 0.5f - 0.5f * c; }

        for (int b = 0; b < BANDS; ++b) {
            double f0 = 40.0 * ai::powd(400.0, (double)b / BANDS), f1 = 40.0 * ai::powd(400.0, (double)(b + 1) / BANDS);
            lo[b] = (int)(f0 * FFT_N / 48000); hi[b] = (int)(f1 * FFT_N / 48000);
            if (lo[b] < 1) lo[b] = 1;
            if (hi[b] <= lo[b]) hi[b] = lo[b] + 1;
            level[b] = peak[b] = 0;
        }
        init = true;
    }
    void fft() {
        for (int i = 1, j = 0; i < FFT_N; ++i) {
            int bit = FFT_N >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) { float tr = re[i]; re[i] = re[j]; re[j] = tr; float ti = im[i]; im[i] = im[j]; im[j] = ti; }
        }
        for (int len = 2; len <= FFT_N; len <<= 1) {
            int step = FFT_N / len;
            for (int i = 0; i < FFT_N; i += len)
                for (int k = 0; k < len / 2; ++k) {
                    float wr = cosT[k * step], wi = sinT[k * step];
                    int a = i + k, b = a + len / 2;
                    float xr = re[b] * wr - im[b] * wi, xi = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - xr; im[b] = im[a] - xi;
                    re[a] += xr; im[a] += xi;
                }
        }
    }
    void update(bool playing) {
        if (!init) setup();
        if (playing) {
            i16 s[FFT_N];
            audio::streamScope(s, FFT_N);
            for (int i = 0; i < FFT_N; ++i) { re[i] = s[i] * win[i] * (1.0f / 32768.0f); im[i] = 0; }
            fft();
        }
        for (int b = 0; b < BANDS; ++b) {
            float v = 0;
            if (playing) {
                float m = 0;
                for (int k = lo[b]; k < hi[b] && k < FFT_N / 2; ++k) { float e = re[k] * re[k] + im[k] * im[k]; if (e > m) m = e; }

                double db = m > 1e-12f ? 10.0 * ai::logd((double)m) / 2.302585093 - 20.0 * 2.4082 : -200;
                v = (float)((db + 66.0) / 66.0);
                if (v < 0) v = 0;
                if (v > 1) v = 1;
            }
            if (v > level[b]) level[b] = level[b] * 0.4f + v * 0.6f;
            else level[b] = level[b] - 0.035f > v ? level[b] - 0.035f : v;
            if (level[b] > peak[b]) peak[b] = level[b];
            else peak[b] = peak[b] - 0.012f > 0 ? peak[b] - 0.012f : 0;
        }
    }
    bool idle() const { for (int b = 0; b < BANDS; ++b) if (level[b] > 0.001f || peak[b] > 0.001f) return false; return true; }
};
}
