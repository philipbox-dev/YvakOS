#include <cassert>
#include <cstdio>
#include <memory>
#include <vector>
#include "desk/rot.hpp"
using namespace yvak;

static void run(int w, int h) {
    std::vector<yvak::u32> clean((size_t)w * h);
    for (size_t i = 0; i < clean.size(); ++i) clean[i] = 0xFF000000u | (yvak::u32)(i * 2654435761u >> 8);
    auto px = clean;
    auto rot = std::make_unique<desk::Rot>(px.data(), clean.data(), w, h, 7);
    auto bad = [&] { size_t n = 0; for (size_t i = 0; i < px.size(); ++i) n += px[i] != clean[i]; return n; };
    for (int k = 0; k <= 100; ++k) rot->step(k);
    if (w >= 64 && h >= 64) assert(bad() > px.size() / 4);
    for (auto v : px) assert(v >> 24 == 0xFF);           // непрозрачность не теряется
    size_t was = bad();
    for (int d = 0; d <= 256; d += 32) { rot->heal(d); assert(bad() <= was); was = bad(); }
    assert(bad() == 0);
}

int main() {
    run(1920, 1080); run(1366, 768); run(65, 64); run(20, 20);
    puts("rot: ок");
}
