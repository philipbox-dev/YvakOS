#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>
#include "drivers/hdainput.hpp"
using namespace yvak;
using namespace yvak::hda::input;

int main() {
    // Dell M4800: гнездо спереди, гнездо док-станции, встроенный.
    Source d[3] = { { BUILTIN }, { JACK, true, false }, { JACK, true, false } };
    assert(choose(d, 3) == 0);
    d[1].present = true; assert(choose(d, 3) == 1);
    Source blind[2] = { { JACK, false, false }, { BUILTIN } };
    assert(choose(blind, 2) == 1);
    Source desk[2] = { { LINE, true, false }, { JACK, true, false } };       // настольный: встроенного нет
    assert(choose(desk, 2) == 1);
    desk[0].present = true; assert(choose(desk, 2) == 0);
    assert(choose(desk, 0) == -1);

    // ALC292: ноль на 0x17, 63 шага по 0,75 дБ. 20 дБ = 26 шагов.
    int q = 80; assert(gainStep(0x80023F17, q) == 0x17 + 26 && q == 2);
    q = 80; assert(gainStep(0x00000000, q) == 0 && q == 80);                 // усилителя нет
    q = 80; assert(gainStep(0x00270300, q) == 2 && q == 0);                  // шаги по 10 дБ
    q = 200; assert(gainStep(0x00270300, q) == 3 && q == 80);
    q = 0; assert(gainStep(0x80023F17, q) == 0x17);

    std::vector<yvak::i16> st(2048), out(1024);
    auto level = [&](float l, float r) {
        Mono m; double e = 0;
        for (int b = 0; b < 40; ++b) {
            for (int i = 0; i < 1024; ++i) { const float s = std::sin((b * 1024 + i) * .06f) * 8000; st[i * 2] = (yvak::i16)(s * l); st[i * 2 + 1] = (yvak::i16)(s * r); }
            m.run(st.data(), 1024, out.data());
        }
        for (auto v : out) e += std::fabs(v);
        return e / 1024;
    };
    assert(level(1, 1) > 4500); assert(level(1, -1) > 4500);                 // перевёрнутый канал не гасит
    assert(level(1, 0) > 4500); assert(level(0, 1) > 4500);
    puts("hdainput: ок");
}
