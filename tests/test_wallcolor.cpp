// Цвета рабочего стола из обоев (ui/wallcolor.hpp).
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "../kernel/src/ui/wallcolor.hpp"

using namespace yvak;
using namespace yvak::wallcolor;

static int hueOf(u32 c) { return toHsl(c).h / 10; }
static int lumOf(u32 c) { return (int)((((c >> 16) & 255) * 299 + ((c >> 8) & 255) * 587 + (c & 255) * 114) / 1000); }
static bool hueNear(int a, int b, int tol) { int d = abs(a - b); if (d > 180) d = 360 - d; return d <= tol; }

int main() {
    // Туда и обратно через HSL: цвет почти не меняется.
    u32 probe[] = { 0xE04A33, 0x161B26, 0xFBF7EE, 0x3776AB, 0xD9A520, 0x808080, 0x00FF00, 0x000000, 0xFFFFFF };
    for (u32 c : probe) {
        u32 back = fromHsl(toHsl(c));
        for (int sh = 0; sh < 24; sh += 8) assert(abs((int)((c >> sh) & 255) - (int)((back >> sh) & 255)) <= 3);
    }

    // Тёмные обои: большая сине-серая заливка и рыжее пятно на десятую часть.
    {
        int W = 400, H = 300;
        std::vector<u32> px(W * H, 0xFF1C2433);
        for (int y = 100; y < 190; ++y) for (int x = 150; x < 280; ++x) px[y * W + x] = 0xFFE0662A;
        Palette p = analyze(px.data(), W, H, W);
        assert(p.ok && p.dark());
        assert(hueNear(hueOf(p.base), hueOf(0x1C2433), 10));
        assert(p.hasAccent && hueNear(hueOf(p.accent), hueOf(0xE0662A), 10));
        // Акцент годится для тёмной темы: светлый, насыщенный, оттенок тот же.
        u32 a = uiAccent(p.accent, true);
        assert(hueNear(hueOf(a), hueOf(0xE0662A), 12) && toHsl(a).l >= 125 && toHsl(a).s >= 130);
    }

    // Светлые серые обои: светлота есть, акцента нет, перекраска ничего не меняет.
    {
        int W = 320, H = 200;
        std::vector<u32> px(W * H);
        for (int i = 0; i < W * H; ++i) { u32 v = 200 + (i % 7); px[i] = 0xFF000000u | (v << 16) | (v << 8) | v; }
        px[5] = 0xFFFF0000;   // одна красная точка - не акцент
        Palette p = analyze(px.data(), W, H, W);
        assert(p.ok && !p.dark() && !p.hasAccent);
        assert(tint(0xFBF7EE, p.base, 60) == 0xFBF7EE);
    }

    // Градиент неба: ячейки сливаются, тон голубой, акцент голубой.
    {
        int W = 256, H = 256;
        std::vector<u32> px(W * H);
        for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
            u32 r = 40 + y / 8, g = 110 + y / 4, b = 200 + y / 6;
            px[y * W + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
        Palette p = analyze(px.data(), W, H, W);
        assert(p.ok && p.hasAccent && hueNear(hueOf(p.accent), 210, 20));
    }

    // Перекраска поверхности: оттенок обоев, светлота своей темы (контраст текста цел).
    {
        u32 window = 0x1D2433, base = 0x6B3A1C;
        u32 t = tint(window, base, 70);
        assert(hueNear(hueOf(t), hueOf(base), 12));
        assert(abs(toHsl(t).l - toHsl(window).l) <= 3);
        assert(toHsl(t).s <= 72);
        u32 light = tint(0xFBF7EE, base, 50);
        assert(abs(lumOf(light) - lumOf(0xFBF7EE)) <= 8);
    }

    // Пустая картинка.
    assert(!analyze(nullptr, 0, 0, 0).ok);
    printf("wallcolor: ok\n");
    return 0;
}
