// Кодировщик JPEG: файл читается независимым декодером (Pillow в make test), а тут
// проверяем то, что Pillow не поймает: границы и картинки меньше одного блока.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include "ui/image.hpp"

using namespace yvak;
using namespace yvak::ui;

namespace yvak::ui {
void* allocBytes(u64 n) { return malloc(n); }
void freeBytes(void* p) { free(p); }
}

static void fill(u32* px, int w, int h) {
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            u32 r = (u32)(x * 255 / (w > 1 ? w - 1 : 1)), g = (u32)(y * 255 / (h > 1 ? h - 1 : 1)), b = (x / 16 + y / 16) & 1 ? 200 : 40;
            px[y * w + x] = 0xFF000000 | r << 16 | g << 8 | b;
        }
}

int main(int argc, char** argv) {
    const int sizes[][2] = { { 1, 1 }, { 7, 3 }, { 16, 16 }, { 17, 33 }, { 320, 241 } };
    for (auto& z : sizes) {
        Surface s;
        s.w = z[0]; s.h = z[1]; s.stride = z[0];
        s.px = (u32*)malloc((size_t)z[0] * z[1] * 4);
        fill(s.px, z[0], z[1]);
        u64 n = 0;
        u8* j = encodeJpeg(s, 90, n);
        assert(j && n > 100);
        assert(j[0] == 0xFF && j[1] == 0xD8 && j[n - 2] == 0xFF && j[n - 1] == 0xD9);
        if (argc > 1) {
            char path[256];
            snprintf(path, sizeof(path), "%s/%dx%d.jpg", argv[1], z[0], z[1]);
            FILE* f = fopen(path, "wb");
            assert(f);
            fwrite(j, 1, n, f);
            fclose(f);
        }
        free(j);
        free(s.px);
    }
    puts("jpeg: OK");
    return 0;
}
