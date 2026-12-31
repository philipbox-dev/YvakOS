// Векторные шрифты: Hack (TrueType) из ресурсов ядра, порча файла, закраска.
// Аргументы: шрифт и строка - нарисовать строку в PGM, для сравнения глазами.
#include "../kernel/src/font/vecfont.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>
using namespace yvak;
namespace yvak::heap {
void* kmalloc(u64 n) { return malloc(n ? n : 1); }
void kfree(void* p) { free(p); }
}
static std::vector<u8> readFile(const char* p) { std::ifstream f(p, std::ios::binary); return { std::istreambuf_iterator<char>(f), {} }; }

static void squareArea() {
    font::Outline o; o.move(0.5f, 0.25f); o.line(3.5f, 0.25f); o.line(3.5f, 2.75f); o.line(0.5f, 2.75f); o.line(0.5f, 0.25f);
    const float m[6] = { 1, 0, 0, 1, 0, 0 };
    font::Raster r; font::Mask k; assert(r.draw(o, m, k));
    int sum = 0; for (int i = 0; i < k.w * k.h; ++i) sum += k.px[(u64)i];
    assert(abs(sum - (int)(3 * 2.5 * 255)) < 12);
    assert(k.px[(u64)(k.w + 1)] == 255);
}

// Все буквы всего шрифта: без падений, маски в разумных пределах.
static int walk(const std::vector<u8>& d) {
    font::VecFont f; font::Outline o; font::Raster r; font::Mask k; int drawn = 0;
    if (!f.open(d.data(), d.size())) return -1;
    float s = 32.0f / (float)f.unitsPerEm();
    const float m[6] = { s, 0, 0, -s, 0, 0 };
    for (int g = 0; g < f.glyphs() && g < 4000; ++g) { f.advance(g); if (f.outline(g, o) && r.draw(o, m, k, 512) && k.w) ++drawn; }
    for (u32 c = 0; c < 0x3000; ++c) f.glyphFor(c);
    char nm[64]; f.nameOf(1, nm, sizeof(nm));
    return drawn;
}

int main(int argc, char** argv) {
    if (argc > 2) {
        auto d = readFile(argv[1]); font::VecFont f; if (!f.open(d.data(), d.size())) { puts("не открылся"); return 1; }
        int px = argc > 3 ? atoi(argv[3]) : 64; float s = (float)px / (float)f.unitsPerEm(), x = 8; int W = 1400, H = px * 2;
        std::vector<u8> im((size_t)(W * H), 255); font::Outline o; font::Raster r; font::Mask k;
        const char* t = argv[2];
        while (*t) {
            u32 c = (u8)*t; int l = c < 0x80 ? 1 : c < 0xE0 ? 2 : 3; if (l == 2) c = (c & 31) << 6 | (t[1] & 63); else if (l == 3) c = (c & 15) << 12 | (t[1] & 63) << 6 | (t[2] & 63); t += l;
            int g = f.glyphFor(c); const float m[6] = { s, 0, 0, -s, x, (float)px * 1.35f };
            if (f.outline(g, o) && r.draw(o, m, k)) for (int j = 0; j < k.h; ++j) for (int i = 0; i < k.w; ++i) { int X = k.x + i, Y = k.y + j; if (X >= 0 && Y >= 0 && X < W && Y < H) { u8& q = im[(size_t)(Y * W + X)]; int v = q - k.px[(u64)(j * k.w + i)]; q = (u8)(v < 0 ? 0 : v); } }
            x += (float)f.advance(g) * s;
        }
        printf("P5\n%d %d\n255\n", W, H); fwrite(im.data(), 1, im.size(), stdout); return 0;
    }
    squareArea();
    auto d = readFile("kernel/assets/Hack-Regular.ttf");
    font::VecFont f; assert(f.open(d.data(), d.size()));
    char nm[64]; assert(f.nameOf(1, nm, sizeof(nm)) && !strcmp(nm, "Hack"));
    assert(f.glyphFor(0x416) && f.glyphFor('A') && !f.glyphFor(0x4E2D) && f.mono() && !f.isCff());
    assert(f.advance(f.glyphFor('i')) == f.advance(f.glyphFor(0x429)));
    assert(walk(d) > 1000);
    // Порча: случайные байты и обрезка. ASan скажет, если чтение вышло за край.
    unsigned seed = 7; auto rnd = [&]() { seed = seed * 1103515245u + 12345u; return seed >> 8; };
    std::vector<std::vector<u8>> all{ d };
    if (argc == 2) all.push_back(readFile(argv[1]));
    for (auto& src : all) for (int round = 0; round < 40; ++round) {
        std::vector<u8> bad = src;
        for (int i = 0, n = 1 + (int)(rnd() % 60); i < n; ++i) bad[rnd() % (round & 1 ? 600 : bad.size())] = (u8)rnd();
        if (round % 5 == 0) bad.resize(rnd() % bad.size());
        std::vector<u8> tight(bad); tight.shrink_to_fit();
        walk(tight);
    }
    puts("test_vecfont: ок");
}
