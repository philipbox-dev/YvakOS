// ЫвакОС - расчёт коэффициентов эквалайзера в double. Подключать только там, где
// разрешена плавающая точка (desk/, тесты): audio/ собирается без SSE.
#pragma once
#include "dsp.hpp"

namespace yvak::audio::dsp {
// Свои sin и exp: в ядре нет libm, а точность тут нужна скромная.
namespace m {
constexpr double PI = 3.14159265358979323846;
inline double sinr(double x) {          // x в [-pi, pi]
    double x2 = x * x, t = x, s = x;
    for (int k = 1; k < 12; ++k) { t *= -x2 / ((2 * k) * (2 * k + 1)); s += t; }
    return s;
}
inline double sin(double x) {
    while (x > PI) x -= 2 * PI;
    while (x < -PI) x += 2 * PI;
    return sinr(x);
}
inline double cos(double x) { return sin(x + PI / 2); }
inline double exp(double x) {
    int k = 0;
    while (x > 0.5) { x -= 0.69314718055994531; ++k; }
    while (x < -0.5) { x += 0.69314718055994531; --k; }
    double t = 1, s = 1;
    for (int i = 1; i < 16; ++i) { t *= x / i; s += t; }
    while (k > 0) { s *= 2; --k; }
    while (k < 0) { s /= 2; ++k; }
    return s;
}
inline double pow10(double x) { return exp(x * 2.30258509299404568); }
}

// Пиковый фильтр из "Audio EQ Cookbook" (R. Bristow-Johnson), Q = 1.41 (около октавы).
inline Biquad peaking(double hz, double db, double rate) {
    Biquad f;
    if (db > -0.01 && db < 0.01) return f;
    double A = m::pow10(db / 40.0), w = 2 * m::PI * hz / rate;
    if (w >= m::PI * 0.98) w = m::PI * 0.98;
    double al = m::sin(w) / (2 * 1.41), c = m::cos(w);
    double a0 = 1 + al / A;
    double s = (double)(1ll << CQ) / a0;
    f.b0 = (i64)((1 + al * A) * s);
    f.b1 = (i64)((-2 * c) * s);
    f.b2 = (i64)((1 - al * A) * s);
    f.a1 = (i64)((-2 * c) * s);
    f.a2 = (i64)((1 - al / A) * s);
    f.flat = false;
    return f;
}


// Все полосы для настроек p при частоте 48 кГц.
inline void design(const Params& p, Biquad out[BANDS]) {
    for (int b = 0; b < BANDS; ++b) {
        int g = p.gainDb[b] < -MAX_DB ? -MAX_DB : p.gainDb[b] > MAX_DB ? MAX_DB : p.gainDb[b];
        out[b] = peaking(BAND_HZ[b], p.eq ? g : 0, 48000.0);
    }
}
}
