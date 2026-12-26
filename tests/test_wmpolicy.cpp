// ЫвакОС - раскладки оконного менеджера: окна внутри области, не перекрываются,
// зазоры одинаковые, всё место занято.
#include <cassert>
#include <cstdio>
#include "ui/wmpolicy.hpp"

using namespace yvak;
using namespace yvak::ui;
using namespace yvak::ui::wmpolicy;

static void checkCover(Rect wa, const Rect* r, int n, int gap) {
    long area = 0;
    Rect inner(wa.x + gap, wa.y + gap, wa.w - gap * 2, wa.h - gap * 2);
    for (int i = 0; i < n; ++i) {
        assert(!r[i].empty());
        assert(r[i].intersect(inner) == r[i]);
        for (int j = 0; j < i; ++j) assert(!r[i].intersects(r[j]));
        area += (long)r[i].w * r[i].h;
    }
    // Всё, что не окна, это зазоры: их доля мала.
    assert(area <= (long)inner.w * inner.h);
    assert(area * 100 >= (long)inner.w * inner.h * 90);
}

int main() {
    Rect wa(0, 30, 1920, 1010);
    Params p;
    Rect out[16];

    assert(!arrange(FLOAT, wa, 3, p, out));

    // Одно окно в плитке занимает всю область без краёв зазора.
    assert(arrange(TILE, wa, 1, p, out));
    assert(out[0] == Rect(8, 38, 1904, 994));

    for (int n = 1; n <= 9; ++n) {
        assert(arrange(TILE, wa, n, p, out)); checkCover(wa, out, n, p.gap);
        assert(arrange(GRID, wa, n, p, out)); checkCover(wa, out, n, p.gap);
    }

    // Главное окно слева и шире стопки, стопка справа одной колонкой.
    arrange(TILE, wa, 3, p, out);
    assert(out[0].x == 8 && out[0].h == 994);
    assert(out[1].x == out[2].x && out[1].x > out[0].right());
    assert(out[0].w > out[1].w);
    assert(out[2].y - out[1].bottom() == p.gap);
    assert(out[2].bottom() == wa.bottom() - p.gap);

    // Два главных.
    Params two = p; two.masters = 2;
    arrange(TILE, wa, 4, two, out);
    assert(out[0].x == out[1].x && out[2].x == out[3].x);

    // Монокль: всё на всю область.
    arrange(MONOCLE, wa, 3, p, out);
    for (int i = 0; i < 3; ++i) assert(out[i] == wa);

    // Сетка из 5: 3 сверху, 2 снизу на всю ширину.
    arrange(GRID, wa, 5, p, out);
    assert(out[0].y == out[2].y && out[3].y == out[4].y && out[3].y > out[0].y);
    assert(out[4].right() == wa.right() - p.gap);

    assert(byId("tile") == TILE && byId("grid") == GRID && byId("monocle") == MONOCLE && byId("x") == FLOAT);
    for (int k = 0; k < KIND_COUNT; ++k) assert(byId(id((Kind)k)) == k);
    printf("wmpolicy: ok\n");
    return 0;
}
