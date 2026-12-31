// Тихие часы: обычный промежуток, через полночь, границы, круглые сутки.
#include <cstdio>
#include "desk/dnd_time.hpp"
using yvak::desk::dnd::quietAt;
int main() {
    int fails = 0;
    auto is = [&](bool want, int h, int m, int a, int b) { if (quietAt(h * 60 + m, a, b) != want) { printf("ПРОВАЛ %d:%02d в %d-%d\n", h, m, a, b); ++fails; } };
    is(true, 22, 0, 22, 8); is(true, 23, 59, 22, 8); is(true, 0, 0, 22, 8); is(true, 7, 59, 22, 8);
    is(false, 8, 0, 22, 8); is(false, 21, 59, 22, 8); is(false, 12, 0, 22, 8);
    is(true, 13, 0, 13, 15); is(true, 14, 59, 13, 15); is(false, 15, 0, 13, 15); is(false, 12, 59, 13, 15);
    is(true, 3, 0, 5, 5); is(true, 5, 0, 5, 5);
    is(true, 23, 30, 23, 0); is(false, 0, 0, 23, 0); is(true, 0, 0, 0, 1);
    if (fails) return 1;
    printf("dnd: ok\n");
}
