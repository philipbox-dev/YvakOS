// ЫвакОС - чернила Доски: ровный край, повторный проход не темнит, штрих по кускам
// совпадает со штрихом целиком.
#include <cassert>
#include <cstdio>
#include <cstring>
#include "desk/board_ink.hpp"

using namespace yvak;
using namespace yvak::desk::ink;

constexpr int W = 200, H = 100;
constexpr u32 WHITE = 0xFFFFFFFF, BLACK = 0xFF000000;

struct Canvas {
    u32 px[W * H];
    u8 mask[W * H];
    Canvas() { for (u32& p : px) p = WHITE; memset(mask, 0, sizeof mask); }
    Target t() { Target r; r.px = px; r.stride = W; r.mask = mask; r.mstride = W; r.cx1 = W; r.cy1 = H; return r; }
    int lum(int x, int y) const { return (int)(px[y * W + x] & 0xFF); }
};

int main() {
    // Прямая из коротких кусков по 3 пикселя: край одинаковый по всей длине.
    static Canvas c;
    Target t = c.t();
    P2 pts[60];
    for (int i = 0; i < 60; ++i) pts[i] = P2{ 10.f + i * 3.f, 50.3f };
    auto pt = [&](int i) { return pts[i]; };
    auto cap = [&](P2 a, P2 b) { capsule(t, a, b, 3.f, BLACK); };
    whole(pt, 60, cap);
    assert(c.lum(100, 50) == 0);                         // середина залита
    int e0 = c.lum(30, 53), mn = e0, mx = e0;
    for (int x = 30; x < 170; ++x) { int v = c.lum(x, 53); if (v < mn) mn = v; if (v > mx) mx = v; }
    printf("край: %d..%d\n", mn, mx);
    assert(mx - mn <= 2);
    assert(c.lum(100, 56) == 255 && c.lum(100, 44) == 255);   // за краем чисто

    // Второй проход тем же штрихом ничего не меняет.
    static u32 before[W * H];
    memcpy(before, c.px, sizeof before);
    whole(pt, 60, cap);
    assert(memcmp(before, c.px, sizeof before) == 0);

    // По кускам, как на ходу (piece на каждую точку и хвост), то же, что целиком.
    static Canvas a, b;
    P2 zig[40];
    for (int i = 0; i < 40; ++i) zig[i] = P2{ 20.f + i * 4.f, 50.f + (i % 2 ? 7.f : -7.f) };
    auto zp = [&](int i) { return zig[i]; };
    Target ta = a.t(), tb = b.t();
    whole(zp, 40, [&](P2 p, P2 q) { capsule(ta, p, q, 2.5f, 0xFF2F5BC4); });
    for (int j = 1; j < 40; ++j) piece(zp, j, [&](P2 p, P2 q) { capsule(tb, p, q, 2.5f, 0xFF2F5BC4); });
    tail(zp, 40, [&](P2 p, P2 q) { capsule(tb, p, q, 2.5f, 0xFF2F5BC4); });
    assert(memcmp(a.px, b.px, sizeof a.px) == 0);

    // Точка - круг нужного размера.
    static Canvas d;
    Target td = d.t();
    tail([&](int) { return P2{ 50.f, 50.f }; }, 1, [&](P2 p, P2 q) { capsule(td, p, q, 4.f, BLACK); });
    assert(d.lum(50, 50) == 0 && d.lum(50, 45) == 255 && d.lum(50, 54) == 255);
    assert(d.lum(50, 46) > 0 && d.lum(50, 46) < 255 && d.lum(46, 50) == d.lum(50, 46));
    printf("test_board_ink: всё сходится\n");
    return 0;
}
