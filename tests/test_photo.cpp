// Правка снимка: поворот и отражение вместе с кадром, границы кадра, цвет.
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "desk/photo_adjust.hpp"
using namespace yvak;
using namespace yvak::desk::photo;
static int fails = 0;
#define OK(c) do { if (!(c)) { printf("ПРОВАЛ %d: %s\n", __LINE__, #c); ++fails; } } while (0)
using Img = std::vector<u32>;

static Img view(const Img& s, int w, int h, const Params& p, Frame c) {
    Img o((size_t)c.w * (size_t)c.h);
    geometry({ s.data(), w, h, w }, p, c, o.data(), c.w);
    return o;
}
static Img turned(const Img& a, int w, int h) { Img o(a.size()); for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) o[(size_t)(x * h + h - 1 - y)] = a[(size_t)(y * w + x)]; return o; }

int main() {
    const int W = 7, H = 5;
    Img s;
    for (int i = 0; i < W * H; ++i) s.push_back(0xFF000000u | (u32)i);
    // Любая цепочка поворотов и отражений: видимое меняется ровно так, как просили.
    for (int round = 0; round < 500; ++round) {
        Params p;
        if (round & 1) p.crop = { 1, 2, 4, 2 };
        Frame c = p.crop.w ? p.crop : fullFrame(p, W, H);
        Img cur = view(s, W, H, p, c);
        for (int k = 0; k < 6; ++k) {
            int w = c.w, h = c.h, op = rand() % 4;
            Img want;
            if (op == 0) { turn(p, W, H, true); want = turned(cur, w, h); }
            else if (op == 1) { turn(p, W, H, false); want = turned(turned(turned(cur, w, h), h, w), w, h); }
            else {
                mirror(p, W, H, op == 3);
                want.resize(cur.size());
                for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) want[(size_t)(y * w + x)] = cur[(size_t)(op == 3 ? (h - 1 - y) * w + x : y * w + w - 1 - x)];
            }
            c = p.crop.w ? p.crop : fullFrame(p, W, H);
            OK(c.x >= 0 && c.y >= 0 && c.x + c.w <= turnedW(p, W, H) && c.y + c.h <= turnedH(p, W, H));
            cur = view(s, W, H, p, c);
            OK(cur == want);
        }
    }
    Frame f = clampFrame({ -5, 900, 3, 5000 }, 1000, 800);
    OK(f.x == 0 && f.y == 0 && f.w == 16 && f.h == 800);
    f = withRatio({ 100, 100, 400, 400 }, 16, 9); OK(f.w == 400 && f.h == 225 && f.x == 100 && f.y == 187);
    f = withRatio({ 0, 0, 100, 400 }, 1, 1); OK(f.w == 100 && f.h == 100 && f.y == 150);

    // Без правок цвет не меняется ни на единицу.
    Params z; Tone none(z);
    for (u32 v = 0; v < 256; ++v) OK(none(0xFF000000u | v * 0x010101u) == (0xFF000000u | v * 0x010101u));
    // Светлее не темнит, порядок яркостей сохраняется при любых положениях ползунков.
    for (int i = 0; i < 300; ++i) {
        Params p; auto r = [] { return rand() % 201 - 100; };
        p.light = r(); p.contrast = r(); p.shadows = r(); p.warm = r();
        Tone t(p);
        for (u32 v = 1; v < 256; ++v) for (int sh = 0; sh < 24; sh += 8) OK((t(0xFF000000u | v * 0x010101u) >> sh & 255) >= (t(0xFF000000u | (v - 1) * 0x010101u) >> sh & 255));
    }
    Params gray; gray.sat = -100;
    u32 g = Tone(gray)(0xFF3080C0u); OK((g & 255) == (g >> 8 & 255) && (g & 255) == (g >> 16 & 255));
    Params hot; hot.light = 100; u32 a = Tone(hot)(0x40201008u); OK((a >> 24) == 0x40 && (a >> 16 & 255) <= 0x40);
    // Резкость: ровное поле не трогает, перепад усиливает.
    Img e(25, 0xFF808080u); e[12] = 0xFFA0A0A0u;
    Params sh; sh.sharp = 100; Img o(25);
    color({ e.data(), 5, 5, 5 }, sh, Tone(sh), o.data(), 5, 0, 5);
    OK(o[0] == 0xFF808080u && (o[12] & 255) > 0xA0 && (o[11] & 255) < 0x80);
    // Тёмный вялый снимок становится светлее и контрастнее.
    Img d(10000); for (size_t i = 0; i < d.size(); ++i) d[i] = 0xFF000000u | (u32)(30 + i % 60) * 0x010101u;
    Params au; autoColor({ d.data(), 100, 100, 100 }, au); OK(au.light > 30 && au.contrast > 30);
    if (fails) return 1;
    printf("photo: ok\n");
}
