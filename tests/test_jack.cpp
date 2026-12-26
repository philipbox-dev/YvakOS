#include <cassert>
#include <cstdio>
#include <initializer_list>
#include "../kernel/src/drivers/jack.hpp"
using yvak::hda::JackFilter;

int main() {
    // Обычная жизнь: вставили, вынули.
    JackFilter a;
    assert(a.sample(false) && !a.plugged());
    int changes = 0;
    for (int i = 0; i < 20; ++i) changes += a.sample(true);
    assert(changes == 1 && a.plugged());
    for (int i = 0; i < 20; ++i) changes += a.sample(false);
    assert(changes == 2 && !a.plugged() && !a.broken());
    // Дребезг штекера при вставке не доходит до динамика.
    JackFilter b;
    b.sample(false); changes = 0;
    for (bool v : { true, false, true, true, true, true, true, true }) changes += b.sample(v);
    assert(changes == 1 && b.plugged());
    // Ритм с фото M6400: 0,3 с есть, 1,2 с нет, 0,6 с есть, 0,9 с нет. Датчик признаётся сломанным.
    JackFilter c;
    changes = 0;
    for (int round = 0; round < 40; ++round)
        for (int run : { 1, -4, 2, -3 }) for (int k = 0; k < (run < 0 ? -run : run); ++k) changes += c.sample(run > 0);
    assert(c.broken() && !c.plugged() && changes <= 2);
    // Кто втыкает наушники раз в минуту, тот не сломан.
    JackFilter d;
    for (int i = 0; i < 4000; ++i) d.sample((i / 200) % 2);
    assert(!d.broken());
    printf("штекер: ok\n");
}
