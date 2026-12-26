// Жесты двумя пальцами (ui/gesture.hpp): прокрутка, щипок, отмена касания.
#include <cassert>
#include <cstdio>
#include "../kernel/src/ui/gesture.hpp"

using namespace yvak::gesture;

static int sumSteps(Tracker& t, int key, int x, int y, Action::Kind kind) {
    Action a[4];
    int n = t.feed(key, true, x, y, a, 4), s = 0;
    for (int i = 0; i < n; ++i) if (a[i].kind == kind) s += a[i].steps;
    return s;
}

int main() {
    // Один палец: никаких жестов.
    {
        Tracker t; Action a[4];
        assert(t.feed(1, true, 100, 100, a, 4) == 0);
        assert(t.feed(1, true, 100, 300, a, 4) == 0);
        assert(t.feed(1, false, 100, 300, a, 4) == 0 && !t.inGesture());
    }
    // Второй палец: касание первого отменяется, жест начат.
    {
        Tracker t; Action a[4];
        t.feed(1, true, 100, 100, a, 4);
        int n = t.feed(2, true, 300, 100, a, 4);
        assert(n == 1 && a[0].kind == Action::CANCEL_TAP && a[0].x == 200 && t.inGesture());
    }
    // Два пальца вниз на 200 точек: прокрутка на 5 шагов (по 40), содержимое едет вниз.
    {
        Tracker t; Action a[4];
        t.feed(1, true, 100, 100, a, 4);
        t.feed(2, true, 300, 100, a, 4);
        int s = 0;
        for (int y = 110; y <= 300; y += 10) { s += sumSteps(t, 1, 100, y, Action::SCROLL); s += sumSteps(t, 2, 300, y, Action::SCROLL); }
        assert(s == 5);
        // Небольшое расхождение пальцев во время прокрутки масштаб не трогает.
        int z = sumSteps(t, 2, 330, 300, Action::ZOOM);
        assert(z == 0);
        // Вверх: обратный знак.
        s = 0;
        for (int y = 290; y >= 100; y -= 10) { s += sumSteps(t, 1, 100, y, Action::SCROLL); s += sumSteps(t, 2, 330, y, Action::SCROLL); }
        assert(s < 0);
    }
    // Щипок: пальцы расходятся вдвое - несколько шагов "крупнее", сходятся - "мельче".
    {
        Tracker t; Action a[4];
        t.feed(1, true, 400, 300, a, 4);
        t.feed(2, true, 600, 300, a, 4);
        int z = 0;
        for (int k = 1; k <= 20; ++k) { z += sumSteps(t, 1, 400 - k * 5, 300, Action::ZOOM); z += sumSteps(t, 2, 600 + k * 5, 300, Action::ZOOM); }
        assert(z >= 5 && z <= 7);   // 200 -> 400: log(2)/log(1.12) ~ 6
        int s = sumSteps(t, 1, 300, 320, Action::SCROLL);
        assert(s == 0);             // режим щипка не превращается в прокрутку
        int zi = 0;
        for (int k = 1; k <= 20; ++k) { zi += sumSteps(t, 1, 300 + k * 5, 300, Action::ZOOM); zi += sumSteps(t, 2, 700 - k * 5, 300, Action::ZOOM); }
        assert(zi < 0);
    }
    // Палец убрали, второй остался: жест не возобновляется, пока не уберут оба.
    {
        Tracker t; Action a[4];
        t.feed(1, true, 100, 100, a, 4);
        t.feed(2, true, 300, 100, a, 4);
        t.feed(2, false, 300, 100, a, 4);
        assert(t.inGesture() && t.fingers() == 1);
        assert(t.feed(1, true, 100, 400, a, 4) == 0);
        t.feed(1, false, 100, 400, a, 4);
        assert(!t.inGesture());
        // Новый жест после полного отрыва работает снова.
        t.feed(3, true, 100, 100, a, 4);
        assert(t.feed(4, true, 300, 100, a, 4) == 1);
    }
    printf("gesture: ok\n");
    return 0;
}
