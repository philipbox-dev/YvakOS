// Проверяем обе роли экрана, кадр полуночи, эпизоды с логотипами и перемотку пробы.
#include "desk/newyear_show.hpp"
#include <cassert>
#include <cstdio>
#include <vector>

using namespace yvak;
using namespace yvak::newyear;

static void serial(void (*job)(int, void*), void* ctx, int n) {
    for (int i = 0; i < n; ++i) job(i, ctx);
}

int main() {
    static_assert(YEAR - secondsLeft(-fastTime(0)) == 827);
    static_assert(fastTime(57) == -60 && fastTime(117) == 0);
    static_assert(secondsLeft(1.0001) == 2 && secondsLeft(1) == 1 && secondsLeft(.0001) == 1);
    alignas(16) static u8 data[4 << 20];
    FILE* f = fopen("kernel/assets/newyear.bin", "rb");
    assert(f);
    const auto size = fread(data, 1, sizeof data, f);
    fclose(f);
    Pack pack;
    assert(pack.open(data, size));
    assert(pack.drop > 34.5 && pack.drop < 34.6);
    static Show show;
    for (int role : {0, 1}) {
        const int w = role ? 320 : 181, h = role ? 181 : 320, stride = w + 3;
        std::vector<u8> mem(Show::needed(w, h));
        std::vector<u32> pixels(stride * h);
        assert(show.begin(&pack, w, h, mem.data(), role, 2));
        for (double t : {-1200., -1027., -60., -10., -1., -.51, -.001, 0., .3, 5., 16., 28., 3600., -12.}) {
            show.frame({pixels.data(), w, h, stride}, t, serial);
            int white = 0;
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    const u32 c = pixels[y * stride + x];
                    assert(c >> 24 == 255);
                    white += c == 0xffffffff;
                }
                assert(pixels[y * stride + w] == 0);
            }
            assert((white == w * h) == (t == 0));
        }
    }
    puts("Новый год: ок");
}
