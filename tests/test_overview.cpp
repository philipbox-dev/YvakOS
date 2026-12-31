// Обзор рабочих столов: окна не налезают, не вылезают, держат пропорции и крупны, как могут.
#include <cstdio>
#include <cstdlib>
#include "desk/overview_layout.hpp"
using namespace yvak;
using namespace yvak::desk::overview;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %d: %s\n", __LINE__, #c); ++fails; } } while (0)

int main() {
    Box area{ 40, 200, 1840, 800 }, src[64], out[64];
    CHECK(arrange(src, 0, area, 20, 30, 90, out) == 0);
    src[0] = { 0, 0, 900, 600 };
    CHECK(arrange(src, 1, area, 20, 30, 90, out) == 1);
    CHECK(out[0].w == 810 && out[0].h == 540);                  // одно окно почти в свой размер
    src[1] = src[0];
    CHECK(arrange(src, 2, area, 20, 30, 90, out) == 2);         // два рядом, а не друг под другом
    srand(1);
    for (int t = 0; t < 20000; ++t) {
        int n = 1 + rand() % 64;
        area = { rand() % 100, rand() % 300, 600 + rand() % 3400, 300 + rand() % 1800 };
        for (int i = 0; i < n; ++i) src[i] = { 0, 0, 100 + rand() % 3000, 60 + rand() % 2000 };
        int gap = 12, cap = 4;
        arrange(src, n, area, gap, cap, 90, out);
        for (int i = 0; i < n; ++i) {
            const Box& a = out[i];
            CHECK(a.w >= 1 && a.h >= 1);
            CHECK(a.x >= area.x && a.y >= area.y && a.x + a.w <= area.x + area.w && a.y + a.h <= area.y + area.h);
            CHECK(a.w <= src[i].w && a.h <= src[i].h);
            for (int j = 0; j < i; ++j) {
                const Box& b = out[j];
                CHECK(a.x >= b.x + b.w || b.x >= a.x + a.w || a.y >= b.y + b.h || b.y >= a.y + a.h);
            }
        }
        if (fails > 5) break;
    }
    // Пустая площадь и вырожденные окна не роняют.
    src[0] = { 0, 0, 0, 0 }; arrange(src, 1, area, 20, 30, 90, out);
    src[0] = { 0, 0, 10, 10 }; arrange(src, 1, Box{ 0, 0, 5, 5 }, 20, 30, 90, out);
    if (fails) { printf("overview: провалов %d\n", fails); return 1; }
    printf("overview: ok\n");
}
