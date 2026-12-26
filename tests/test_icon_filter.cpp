// ЫвакОС - фильтры значков (ui/icon_filter.hpp): серый без цвета, монохром идёт от тёмного
// конца к светлому, круг срезает углы и не трогает середину, прозрачность сохраняется.
#include <cassert>
#include <cstdio>
#include <vector>
#include "ui/icon_filter.hpp"

using namespace yvak;
using namespace yvak::ui;

constexpr int N = 32;

static void grayHasNoColor() {
    std::vector<u32> src(N * N, 0xFF3080F0u), dst(N * N);
    iconfilter::apply(iconfilter::GRAY, src.data(), dst.data(), N, N, 0, 0);
    for (u32 p : dst) { assert(((p >> 16) & 255) == (p & 255) && ((p >> 8) & 255) == (p & 255)); assert(p >> 24 == 255); }
}

static void monoMapsEnds() {
    std::vector<u32> src = { 0xFF000000u, 0xFFFFFFFFu, 0x80808080u, 0 }, dst(4);
    iconfilter::apply(iconfilter::MONO, src.data(), dst.data(), 4, 1, 0xFF102030u, 0xFFF0E0D0u);
    assert(dst[0] == 0xFF102030u);
    assert(dst[1] == 0xFFF0E0D0u);
    assert(dst[2] >> 24 == 0x80);
    assert(dst[3] == 0);
}

static void roundCutsCorners() {
    std::vector<u32> src(N * N, 0xFFFFFFFFu), dst(N * N);
    iconfilter::apply(iconfilter::ROUND, src.data(), dst.data(), N, N, 0, 0);
    assert(dst[0] == 0 && dst[N - 1] == 0 && dst[(N - 1) * N] == 0);
    assert(dst[(N / 2) * N + N / 2] == 0xFFFFFFFFu);
    assert(dst[(N / 2) * N] != 0);   // край по середине стороны ещё виден
}

int main() {
    grayHasNoColor();
    monoMapsEnds();
    roundCutsCorners();
    std::puts("test_icon_filter: ok");
}
