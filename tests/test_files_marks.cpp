// Файлы: выделение нескольких строк мышью и клавишами.
#include "desk/files_marks.hpp"
#include <cstdio>

using yvak::desk::FileMarks;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

int main() {
    static FileMarks m;
    const int N = 10;
    CHECK(!m.press(3, true, false, false) && m.count(N) == 1 && m.has(3));
    m.press(5, true, true, false);
    CHECK(m.count(N) == 2 && m.has(5));
    m.press(5, true, true, false);
    CHECK(m.count(N) == 1 && !m.has(5));
    m.press(8, true, false, true);                      // Shift от якоря 5
    CHECK(m.count(N) == 4 && m.has(5) && m.has(8) && !m.has(3));
    m.press(1, true, true, true);                       // Ctrl+Shift добавляет
    CHECK(m.count(N) == 8 && m.has(1));
    CHECK(m.press(6, true, false, false) && m.count(N) == 8);   // может, потащат всё
    CHECK(!m.press(6, false, false, false) && m.count(N) == 8); // меню на всю пачку
    m.single(6);
    CHECK(m.count(N) == 1 && m.first(N) == 6);
    m.press(-1, true, true, false);
    CHECK(m.count(N) == 1);
    m.press(-1, true, false, false);
    CHECK(m.count(N) == 0 && m.first(N) == -1);
    m.all(N);
    CHECK(m.count(N) == N && !m.has(N));
    m.clear(); m.anchor = -1;
    m.range(4, false);
    CHECK(m.count(N) == 1 && m.has(4));
    m.range(5000, false);
    CHECK(m.count(N) == 1);
    if (!fails) printf("files_marks: ok\n");
    return fails ? 1 : 0;
}
