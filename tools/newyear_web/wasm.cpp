// Тот же кадр, что в ЫвакОС. Для Canvas меняем порядок каналов BGRA на RGBA.
#include "desk/newyear_show.hpp"

using namespace yvak;
using namespace yvak::newyear;

static Pack pack;
static Show show;
static constexpr int limit = 1280 * 720;
alignas(16) static u8 assets[4 << 20];
static u32 pixels[limit], scratch[limit / 2 + 16];

static void serial(void (*job)(int, void*), void* ctx, int n) {
    for (int i = 0; i < n; ++i) job(i, ctx);
}

extern "C" {
u8* buffer(u32 size) { return size <= sizeof assets ? assets : nullptr; }
u32* setup(int w, int h, int role, int quality, u32 size) {
    if (w < 4 || h < 4 || w > 4096 || h > 4096 || w * h > limit ||
        Show::needed(w, h) > sizeof scratch || !buffer(size) || !pack.open(assets, size)) return nullptr;
    return show.begin(&pack, w, h, scratch, role, quality) ? pixels : nullptr;
}
void draw(double seconds) {
    const int w = show.width(), h = show.height();
    show.frame({pixels, w, h, w}, seconds, serial);
    for (int i = 0; i < w * h; ++i) {
        const u32 c = pixels[i];
        pixels[i] = (c & 0xff00ff00) | ((c & 255) << 16) | ((c >> 16) & 255);
    }
}
double fast(double elapsed) { return fastTime(elapsed); }
}
