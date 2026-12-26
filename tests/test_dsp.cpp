// ЫвакОС - обработка выхода: эквалайзер, ширина, моно, реверберация.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>
#include "audio/dsp_design.hpp"

using namespace yvak;
using namespace yvak::audio::dsp;

static double gainAt(Processor& p, double hz) {
    std::vector<i32> b(48000 * 2);
    for (int i = 0; i < 48000; ++i) b[i * 2] = b[i * 2 + 1] = (i32)(1000000 * std::sin(2 * M_PI * hz * i / 48000.0));
    p.process(b.data(), 48000);
    double peak = 0;
    for (int i = 24000; i < 48000; ++i) peak = std::fmax(peak, std::fabs((double)b[i * 2]));
    return peak / 1000000.0;
}

static void setP(Processor& pr, const Params& p) { Biquad c[BANDS]; design(p, c); pr.set(p, c); }

int main() {
    // Свои sin и exp против libm.
    for (double x = -3; x <= 3; x += 0.37) assert(std::fabs(m::sin(x) - std::sin(x)) < 1e-9);
    for (double x = -3; x <= 3; x += 0.41) assert(std::fabs(m::exp(x) / std::exp(x) - 1) < 1e-9);

    Processor flat;
    Params p; p.eq = true;
    setP(flat, p);
    std::vector<i32> b = { 123, -456, 789, 1000000, -5, 6 };
    std::vector<i32> c = b;
    flat.process(c.data(), 3);
    assert(b == c);                                   // ровный эквалайзер ничего не меняет

    Processor eq;
    p.gainDb[5] = 6;                                  // 1 кГц +6 дБ
    setP(eq, p);
    double g1k = gainAt(eq, 1000);
    assert(g1k > 1.85 && g1k < 2.15);
    Processor eq2; setP(eq2, p);
    double g62 = gainAt(eq2, 62);
    assert(g62 > 0.95 && g62 < 1.08);                 // далёкая полоса почти не задета

    Processor cut; Params pc; pc.eq = true; pc.gainDb[1] = -12; setP(cut, pc);
    double gc = gainAt(cut, 62);
    assert(gc > 0.2 && gc < 0.3);                     // -12 дБ = 0.25

    Processor mono; Params pm; pm.mono = true; setP(mono, pm);
    std::vector<i32> s = { 1000, -1000, 400, 200 };
    mono.process(s.data(), 2);
    assert(s[0] == s[1] && s[2] == s[3] && s[0] == 0 && s[2] == 300);

    Processor wide; Params pw; pw.width = 200; setP(wide, pw);
    std::vector<i32> w = { 300, 100 };
    wide.process(w.data(), 1);
    assert(w[0] == 400 && w[1] == 0);

    // Реверберация: после щелчка остаётся хвост, и он затухает, а не растёт.
    Processor rv; Params pr; pr.reverb = 50; pr.room = 2; setP(rv, pr);
    std::vector<i32> imp(48000 * 2 * 4, 0);
    imp[0] = imp[1] = 1 << 22;
    rv.process(imp.data(), 48000 * 4);
    auto energy = [&](int from, int to) { double e = 0; for (int i = from; i < to; ++i) e += std::fabs((double)imp[i * 2]); return e; };
    double early = energy(2000, 26000), late = energy(48000 * 3, 48000 * 4);
    assert(early > 0);
    assert(late < early * 0.05);
    for (i32 v : imp) assert(v < (1 << 24) && v > -(1 << 24));

    // Пресеты в пределах шкалы.
    for (int k = 0; k < PRESETS; ++k) for (int i = 0; i < BANDS; ++i) assert(PRESET_DB[k][i] >= -MAX_DB && PRESET_DB[k][i] <= MAX_DB);
    printf("test_dsp: ok (1 кГц +6 дБ = %.2f, 62 Гц = %.2f, -12 дБ = %.2f)\n", g1k, g62, gc);
    return 0;
}
