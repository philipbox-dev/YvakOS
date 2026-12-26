// ЫвакОС - размытие фона экрана входа (ui/boxblur.hpp): ровный цвет остаётся собой,
// резкая граница становится плавной, яркость в среднем сохраняется.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "ui/boxblur.hpp"

using namespace yvak;
using namespace yvak::ui;

struct Img {
    std::vector<u32> px;
    Surface s;
    Img(int w, int h, u32 fill) : px((size_t)w * h, fill) { s.px = px.data(); s.w = w; s.h = h; s.stride = w; }
};

static void flatStaysFlat() {
    Img im(64, 40, 0xFF336699u);
    std::vector<u32> tmp(64);
    boxblur::blur(im.s, 9, tmp.data());
    for (u32 v : im.px) assert(v == 0xFF336699u);
}

static void edgeBecomesSoft() {
    Img im(80, 10, 0xFF000000u);
    for (int y = 0; y < 10; ++y) for (int x = 40; x < 80; ++x) im.px[y * 80 + x] = 0xFFFFFFFFu;
    long long before = 0;
    for (u32 v : im.px) before += v & 255;
    std::vector<u32> tmp(80);
    boxblur::blur(im.s, 8, tmp.data());
    int mid = (int)(im.px[5 * 80 + 40] & 255);
    assert(mid > 60 && mid < 200);
    for (int x = 1; x < 80; ++x) assert((im.px[5 * 80 + x] & 255) >= (im.px[5 * 80 + x - 1] & 255));
    assert((im.px[5 * 80 + 0] >> 24) == 255);
    long long after = 0;
    for (u32 v : im.px) after += v & 255;
    assert(std::llabs(after - before) < before / 50);
}

int main() {
    flatStaysFlat();
    edgeBecomesSoft();
    std::puts("test_boxblur: ok");
}
