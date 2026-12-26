// Панели Терминала: разделение, закрытие, раскладка и переход Alt+стрелками.
#include "desk/term_split.hpp"
#include <cstdio>

using yvak::desk::SplitTree;
using yvak::desk::SplitRect;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

int main() {
    SplitTree t;
    SplitRect r[SplitTree::MAX_PANES];
    CHECK(t.count() == 1);
    t.layout({ 0, 0, 1000, 600 }, 0, r);
    CHECK(r[0].w == 1000 && r[0].h == 600);

    // Слева 0, справа 1.
    int p1 = t.split(0, true);
    CHECK(p1 == 1 && t.count() == 2);
    t.layout({ 0, 0, 1000, 600 }, 10, r);
    CHECK(r[0].x == 0 && r[0].w == 495 && r[1].x == 505 && r[1].w == 495 && r[1].h == 600);

    // Правую делим пополам по высоте: 1 сверху, 2 снизу.
    int p2 = t.split(1, false);
    CHECK(p2 == 2 && t.count() == 3);
    t.layout({ 0, 0, 1000, 600 }, 10, r);
    CHECK(r[0].h == 600);
    CHECK(r[1].x == 505 && r[1].y == 0 && r[1].h == 295);
    CHECK(r[2].x == 505 && r[2].y == 305 && r[2].h == 295);

    // Переходы: из 0 вправо - ближняя по центру; из 2 вверх - 1; из 1 влево - 0.
    CHECK(t.neighbour(1, -1, 0, r) == 0);
    CHECK(t.neighbour(2, 0, -1, r) == 1);
    CHECK(t.neighbour(1, 0, 1, r) == 2);
    CHECK(t.neighbour(0, -1, 0, r) == -1);
    int right = t.neighbour(0, 1, 0, r);
    CHECK(right == 1 || right == 2);

    // Четвёртая, а пятой нет.
    CHECK(t.split(0, false) == 3 && t.count() == 4);
    CHECK(t.split(2, true) == -1 && t.count() == 4);

    // Закрыли 1: место справа целиком у 2.
    CHECK(t.close(1) == 2);   // фокус к той, что заняла место
    t.layout({ 0, 0, 1000, 600 }, 10, r);
    CHECK(t.count() == 3 && !t.has(1));
    CHECK(r[2].x == 505 && r[2].y == 0 && r[2].h == 600);
    CHECK(r[0].h == 295 && r[3].y == 305);

    // Закрыли 0 и 3: осталась одна 2 на всё окно, её закрыть нельзя.
    CHECK(t.close(0) >= 0);
    CHECK(t.close(3) == 2);
    t.layout({ 0, 0, 1000, 600 }, 10, r);
    CHECK(t.count() == 1 && r[2].w == 1000 && r[2].h == 600);
    CHECK(t.close(2) == -1);

    // После закрытий снова можно делить: освободившиеся номера идут в дело.
    CHECK(t.split(2, true) == 0 && t.split(0, true) == 1 && t.split(1, false) == 3);
    CHECK(t.count() == 4);

    if (fails) { printf("term_split: провалов %d\n", fails); return 1; }
    printf("term_split: ok\n");
    return 0;
}
