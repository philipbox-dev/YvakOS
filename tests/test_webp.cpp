// Декодер WebP сверяется с Pillow, а потом получает испорченные файлы: наклейки шлют
// чужие люди, и разбор идёт прямо в ядре. Под ASan любой выход за буфер роняет тест.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "ui/image.hpp"

using namespace yvak;
using namespace yvak::ui;

namespace yvak::ui {
bool isWebp(const u8* d, u64 n);
bool webpSize(const u8* d, u64 n, int& w, int& h);
bool decodeWebp(const u8* d, u64 n, Surface& out);
void* allocBytes(u64 n) { return malloc(n); }
void freeBytes(void* p) { free(p); }
bool Surface::alloc(int w_, int h_) {
    px = (u32*)malloc((size_t)w_ * h_ * 4);
    w = w_; h = h_; stride = w_; owned = true;
    return px != nullptr;
}
void Surface::release() { if (owned) free(px); px = nullptr; owned = false; }
}

static std::vector<u8> readFile(const char* p) {
    FILE* f = fopen(p, "rb");
    assert(f);
    std::vector<u8> d;
    u8 b[65536];
    size_t n;
    while ((n = fread(b, 1, sizeof(b), f))) d.insert(d.end(), b, b + n);
    fclose(f);
    return d;
}

// Сравниваю без знания о premultiply: эталон Pillow приведён к нему же в генераторе.
static void compare(const char* dir, const char* name, int tolerance) {
    char a[256], b[256];
    snprintf(a, sizeof(a), "%s/%s.webp", dir, name);
    snprintf(b, sizeof(b), "%s/%s.raw", dir, name);
    auto web = readFile(a), raw = readFile(b);
    int w = 0, h = 0;
    assert(isWebp(web.data(), web.size()));
    assert(webpSize(web.data(), web.size(), w, h));
    assert((size_t)w * h * 4 == raw.size());
    Surface s;
    assert(decodeWebp(web.data(), web.size(), s));
    long sum = 0, count = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            u32 c = s.row(y)[x];
            const u8* e = raw.data() + ((size_t)y * w + x) * 4;
            int got[4] = { (int)(c >> 16 & 255), (int)(c >> 8 & 255), (int)(c & 255), (int)(c >> 24) };
            for (int i = 0; i < 4; ++i) { sum += abs(got[i] - e[i]); ++count; }
        }
    double mean = (double)sum / (double)count;
    printf("webp %s: %dx%d, средняя ошибка %.2f\n", name, w, h, mean);
    fflush(stdout);
    assert(mean <= tolerance);
    s.release();
}

static void corrupt(const char* dir, const char* name) {
    char a[256];
    snprintf(a, sizeof(a), "%s/%s.webp", dir, name);
    auto web = readFile(a);
    srand(0x57454250);
    for (size_t cut = 0; cut < web.size(); cut += 1 + web.size() / 97) {
        std::vector<u8> t(web.begin(), web.begin() + (long)cut);
        Surface s;
        if (decodeWebp(t.data(), t.size(), s)) s.release();
    }
    for (int round = 0; round < 2000; ++round) {
        auto t = web;
        for (int k = 0; k < 1 + round % 24; ++k) t[(size_t)rand() % t.size()] = (u8)rand();
        Surface s;
        if (decodeWebp(t.data(), t.size(), s)) s.release();
    }
}

int main(int, char** argv) {
    const char* dir = argv[1];
    compare(dir, "lossless", 0);
    compare(dir, "alpha", 1);   // округление premultiply
    compare(dir, "lossy", 3);
    compare(dir, "lossy_alpha", 4);
    corrupt(dir, "lossless");
    corrupt(dir, "lossy");
    corrupt(dir, "lossy_alpha");
    int w, h;
    const u8 junk[32] = { 'R', 'I', 'F', 'F' };
    assert(!isWebp(junk, sizeof(junk)) && !webpSize(junk, sizeof(junk), w, h));
    puts("webp: OK");
    return 0;
}
