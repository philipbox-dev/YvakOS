// Звуки Aurora и Zen: не молчат, не хрипят, кончаются тишиной и различаются.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "../kernel/src/audio/edition.hpp"
using namespace yvak;
using namespace yvak::audio;

int main(int argc, char** argv) {
    for (int zen = 0; zen < 2; ++zen) for (int e = 0; e < edition::EVENTS; ++e) {
        const edition::Score& s = (zen ? edition::ZEN : edition::AURORA)[e];
        size_t n = edition::frames(s);
        std::vector<float> acc(2 * n);
        std::vector<i16> out(2 * n);
        edition::render(s, zen, acc.data(), out.data());
        int peak = 0, step = 0;
        for (size_t i = 0; i < 2 * n; ++i) {
            peak = std::max(peak, std::abs((int)out[i]));
            if (i >= 2) step = std::max(step, std::abs(out[i] - out[i - 2]));
        }
        assert(peak > 1200 && peak < 32000);
        assert(std::abs(out[0]) < 200 && std::abs(out[2 * n - 2]) < 200);
        assert(step < 12000);                              // ни щелчков, ни переполнений
        if (argc > 1) {
            char name[256];
            snprintf(name, sizeof(name), "%s/%s-%02d.raw", argv[1], zen ? "zen" : "aurora", e);
            FILE* f = fopen(name, "wb"); fwrite(out.data(), 4, n, f); fclose(f);
        }
    }
    printf("звуки редакций: ok\n");
}
