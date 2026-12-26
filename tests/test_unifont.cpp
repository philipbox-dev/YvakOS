// Запасной шрифт: поиск глифа, размеры, маска не пустая и не вылезает за ячейку.
#include "ui/unifont.hpp"
#include "ui/core.hpp"
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace yvak::ui {
void* allocBytes(u64 n) { return calloc(1, n); }
void freeBytes(void* p) { free(p); }
bool Surface::alloc(int, int) { return false; }   // png.cpp тянется через ui/packed.cpp
}
using namespace yvak::ui;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static int ink(const Glyph& g) { int s = 0; for (int i = 0; i < g.w * g.h; ++i) s += g.bmp[i]; return s; }

int main(int argc, char** argv) {
    const char* path = argc > 1 ? argv[1] : "kernel/assets/unifont.bin";
    FILE* f = fopen(path, "rb");
    if (!f) { printf("нет %s\n", path); return 1; }
    std::vector<unsigned char> d;
    for (int c; (c = fgetc(f)) != EOF;) d.push_back((unsigned char)c);
    fclose(f);
    unifont::setData(d.data(), d.size());

    CHECK(unifont::has(0x3A9));      // греческая омега
    CHECK(unifont::has(0x2192));     // стрелка
    CHECK(unifont::has(0x4E2D));     // иероглиф
    CHECK(unifont::has(0x1D400));    // математическая A из плоскости 1
    CHECK(!unifont::has(0x10FFFF));

    Glyph g{};
    CHECK(unifont::glyph(14, 0x3A9, g));
    CHECK(g.w == 8 && g.h == 16 && g.by == 14 && g.adv64 == 8 * 64);
    CHECK(ink(g) > 0);
    Glyph c{};
    CHECK(unifont::glyph(14, 0x4E2D, c));
    CHECK(c.w == 16 && c.adv64 == 16 * 64 && ink(c) > 0);
    Glyph big{};
    CHECK(unifont::glyph(28, 0x3A9, big));
    CHECK(big.w == 16 && big.h == 32 && big.by == 28);
    CHECK(ink(big) > ink(g) * 3);
    Glyph huge{};
    CHECK(unifont::glyph(200, 0x4E2D, huge));
    CHECK(huge.w <= 64 && huge.h <= 64);
    int adv = 0;
    CHECK(unifont::advance64(14, 0x4E2D, adv) && adv == 16 * 64);
    // Повторный вызов отдаёт ту же маску из кэша, а не мусор.
    Glyph again{};
    CHECK(unifont::glyph(14, 0x3A9, again) && ink(again) == ink(g));

    unifont::setData(nullptr, 0);
    CHECK(!unifont::has(0x3A9));
    unsigned char bad[16] = { 'X', 'X', 'X', 'X' };
    unifont::setData(bad, sizeof bad);
    CHECK(!unifont::has(0x3A9));

    if (!fails) printf("unifont: ok\n");
    return fails ? 1 : 0;
}
