// Вкладки Файлов: порядок, активная вкладка после закрытия, закрыть слева, справа, другие.
#include "desk/files_tabs.hpp"
#include <cstdio>

using yvak::desk::FileTabs;
using yvak::desk::FileTab;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static int D[16];
static void* d(int i) { return &D[i]; }

int main() {
    FileTabs t;
    CHECK(t.open(d(0)) == 0 && t.cur == 0 && t.n == 1);
    CHECK(t.open(d(1)) == 1);
    CHECK(t.open(d(2)) == 2);
    t.cur = 0;
    CHECK(t.open(d(3)) == 1);                    // встаёт справа от текущей
    CHECK(t.tab[1].dir == d(3) && t.tab[2].dir == d(1) && t.n == 4);
    CHECK(t.tab[1].nh == 1 && t.tab[1].hist[0] == d(3));

    // 0 3 1 2, текущая 1 (папка 3)
    t.close(1);
    CHECK(t.n == 3 && t.cur == 1 && t.tab[1].dir == d(1));
    t.cur = 2;
    t.close(2);
    CHECK(t.n == 2 && t.cur == 1);
    t.close(0);
    CHECK(t.n == 1 && t.cur == 0 && t.tab[0].dir == d(1));
    t.close(0);                                  // последнюю не закрываем
    CHECK(t.n == 1);

    FileTabs u;
    for (int i = 0; i < 5; ++i) u.open(d(i));   // 0 1 2 3 4, текущая 4
    u.closeLeft(2);
    CHECK(u.n == 3 && u.tab[0].dir == d(2) && u.cur == 2);
    u.cur = 1;
    u.closeRight(1);
    CHECK(u.n == 2 && u.cur == 1 && u.tab[1].dir == d(3));
    u.open(d(7));
    u.closeOthers(0);
    CHECK(u.n == 1 && u.cur == 0 && u.tab[0].dir == d(2));

    FileTabs f;
    for (int i = 0; i < FileTabs::MAX; ++i) CHECK(f.open(d(i % 16)) >= 0);
    CHECK(f.open(d(0)) == -1);
    f.cur = 0; f.next(-1);
    CHECK(f.cur == FileTabs::MAX - 1);
    f.next(1);
    CHECK(f.cur == 0);

    FileTab out;
    CHECK(f.detach(3, out) && out.dir == d(3) && f.n == FileTabs::MAX - 1);
    FileTabs one; one.open(d(0));
    CHECK(!one.detach(0, out));

    // Перетаскивание: порядок меняется, активной остаётся та же вкладка.
    FileTabs m;
    for (int i = 0; i < 5; ++i) m.open(d(i));   // 0 1 2 3 4, текущая 4
    CHECK(m.move(4, 1) == 1 && m.cur == 1 && m.tab[1].dir == d(4) && m.tab[2].dir == d(1));
    m.cur = 3;                                   // 0 4 1 2 3, текущая 2
    CHECK(m.move(0, 4) == 4 && m.cur == 2 && m.tab[2].dir == d(2) && m.tab[4].dir == d(0));
    CHECK(m.move(4, 0) == 0 && m.cur == 3 && m.tab[3].dir == d(2));
    CHECK(m.move(9, 0) == -1);

    // Закреплённые стоят слева, с обычными не смешиваются и переживают "закрыть другие".
    CHECK(m.pin(3, true) == 0 && m.cur == 0 && m.tab[0].dir == d(2) && m.pinnedCount() == 1);
    CHECK(m.move(0, 3) == 0);
    CHECK(m.move(3, 0) == 1);
    m.cur = 0;
    CHECK(m.open(d(9)) == 1 && !m.tab[1].pinned);
    m.closeOthers(3);
    CHECK(m.n == 2 && m.tab[0].dir == d(2) && m.cur == 1);
    CHECK(m.pin(0, false) == 0 && m.pinnedCount() == 0);

    if (!fails) printf("files_tabs: ok\n");
    return fails ? 1 : 0;
}
