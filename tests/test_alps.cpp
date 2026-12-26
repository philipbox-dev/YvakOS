// Разбор пакетов тачпада ALPS v3 Rushmore на записанной с железа трассе.
// Драйвер собирается под хост целиком, подменяются только порты и время.
#include "alps_trace.h"
#include "../kernel/src/drivers/mouse.cpp"
#include <cstdio>

extern yvak::u64 g_ticks;
using namespace yvak;
using namespace yvak::mouse;

int g_fails = 0;

void check(bool ok, const char* what) {
    printf("   %s  %s\n", ok ? "ok   " : "ПЛОХО", what);
    if (!ok) ++g_fails;
}

void startRush() {
    g_native = 31; g_geom = GEOM_RUSH; g_abs = false; g_fallback = false;
    g_an = 0; g_phase = 0; g_good = 0; g_lastByte = 0;
    g_rushF = 0; g_rushMp = 0; g_stickX = g_stickY = 0;
    g_tpBtn = g_tsBtn = g_tapBtn = 0; g_t = Touch{};
    g_left = false; g_right = false; g_middle = false; g_lastBtn = 0;
    g_qh = 0; g_qn = 0; g_updated = false;
    g_info = Info{}; g_info.proto = 31;
    g_prefs = Prefs{};
    g_ticks = 0;
}

int g_maxFingers = 0;

void feed(const unsigned char* p, unsigned n) {
    for (unsigned i = 0; i + 6 <= n; i += 6) {
        g_ticks += 10;
        for (int k = 0; k < 6; ++k) rushByte(p[i + k]);
        if (g_info.fingers > g_maxFingers) g_maxFingers = g_info.fingers;
    }
}

struct Sum {
    long dx = 0, dy = 0, dz = 0;
    int lc = 0, rc = 0, mc = 0, events = 0;
};

Sum drain() {
    Sum s;
    Delta d;
    bool pl = false, pr = false, pm = false;
    while (poll(d)) {
        ++s.events;
        s.dx += d.dx; s.dy += d.dy; s.dz += d.dz;
        if (d.left && !pl) ++s.lc;
        if (d.right && !pr) ++s.rc;
        if (d.middle && !pm) ++s.mc;
        pl = d.left; pr = d.right; pm = d.middle;
    }
    return s;
}

int stX(const unsigned char* p) { return ((p[1] & 0x7F) << 4) | ((p[4] & 0x30) >> 2) | ((p[0] & 0x30) >> 4); }
int stY(const unsigned char* p) { return ((p[2] & 0x7F) << 4) | (p[4] & 0x0F); }

int main() {
    printf("ALPS v3 Rushmore, трасса с Dell Precision M4800\n");

    printf("1. Один палец ведёт по площадке\n");
    startRush(); g_maxFingers = 0;
    feed(TRACE_ONE, sizeof(TRACE_ONE));
    Sum s = drain();
    check(g_info.packets == sizeof(TRACE_ONE) / 6, "разобраны все пакеты");
    check(g_info.syncErr == 0, "сбоев синхронизации нет");
    check(g_maxFingers == 1, "палец всё время один");
    check(g_info.tx >= 119 && g_info.tx <= 1908, "x в границах площадки");
    check(g_info.ty >= 165 && g_info.ty <= 1400, "y в границах площадки");
    {
        const unsigned char* first = TRACE_ONE;
        const unsigned char* last = TRACE_ONE + sizeof(TRACE_ONE) - 6;
        int wantX = stX(last) - stX(first), wantY = stY(last) - stY(first);
        check((wantX > 0) == (s.dx > 0) && s.dx != 0, "указатель поехал по x туда же, куда палец");
        // У Rushmore y растёт вниз, как и у указателя: проверено на живом M4800,
        // первая сборка ехала наоборот.
        check((wantY > 0) == (s.dy > 0) && s.dy != 0, "указатель поехал по y туда же, куда палец");
        printf("      палец %+d %+d, указатель %+ld %+ld, событий %d\n", wantX, wantY, s.dx, s.dy, s.events);
    }
    check(s.dz == 0, "прокрутки одним пальцем нет");

    printf("2. Прокрутка двумя пальцами\n");
    startRush(); g_maxFingers = 0;
    feed(TRACE_TWO, sizeof(TRACE_TWO));
    s = drain();
    check(g_maxFingers == 2, "опознаны два пальца");
    check(g_info.syncErr == 0, "сбоев синхронизации нет");
    check(s.dz != 0, "прокрутка пошла");
    check(g_info.wheelEvents > 0, "прокрутка попала в счётчик");
    printf("      прокрутка %+ld, событий %d\n", s.dz, s.events);

    printf("3. Трекпоинт\n");
    startRush(); g_maxFingers = 0;
    feed(TRACE_STICK, sizeof(TRACE_STICK));
    s = drain();
    check(g_info.packets == sizeof(TRACE_STICK) / 6, "разобраны все пакеты");
    check(g_maxFingers == 0, "касаний не придумано");
    check(s.dx != 0 && s.dy != 0, "указатель поехал");
    printf("      указатель %+ld %+ld, событий %d\n", s.dx, s.dy, s.events);

    printf("4. Пустые пакеты отпущенного трекпоинта\n");
    startRush();
    {
        const unsigned char idle[] = { 0xcf, 0x00, 0x00, 0x48, 0x00, 0x3f,
                                       0xcf, 0x00, 0x00, 0x48, 0x00, 0x3f };
        feed(idle, sizeof(idle));
        s = drain();
        check(s.events == 0, "ничего не двигают");
    }

    printf("5. Кнопки\n");
    startRush();
    feed(TRACE_BTN_LEFT, sizeof(TRACE_BTN_LEFT));
    s = drain();
    check(s.lc == 1 && s.rc == 0 && s.mc == 0, "левая кнопка тачпада");
    startRush();
    feed(TRACE_BTN_RIGHT, sizeof(TRACE_BTN_RIGHT));
    s = drain();
    check(s.rc == 1 && s.lc == 0 && s.mc == 0, "правая кнопка тачпада");
    startRush();
    feed(TRACE_BTN_STICK, sizeof(TRACE_BTN_STICK));
    s = drain();
    check(s.lc == 1 && s.rc == 1 && s.mc == 1, "три кнопки трекпоинта");

    printf("6. Щелчок касанием\n");
    startRush();
    feed(TRACE_TAP, sizeof(TRACE_TAP));
    s = drain();
    check(s.lc == 1, "касание дало щелчок левой");
    check(!g_left && !g_right && !g_middle, "кнопка отпущена");

    printf("7. Касание не считается щелчком, если выключено\n");
    startRush();
    g_prefs.tap = false;
    feed(TRACE_TAP, sizeof(TRACE_TAP));
    s = drain();
    check(s.lc == 0, "щелчка нет");

    printf("8. Потеря синхронизации и возврат\n");
    startRush();
    {
        unsigned char buf[sizeof(TRACE_ONE) + 1];
        for (unsigned i = 0; i < 30; ++i) buf[i] = TRACE_ONE[i];
        buf[30] = 0x55;
        for (unsigned i = 30; i < sizeof(TRACE_ONE); ++i) buf[i + 1] = TRACE_ONE[i];
        for (unsigned i = 0; i < sizeof(buf); ++i) {
            if (i % 6 == 0) g_ticks += 10;
            rushByte(buf[i]);
        }
        s = drain();
        check(g_info.syncErr > 0, "сбой замечен");
        check(g_info.packets >= sizeof(TRACE_ONE) / 6 - 3, "разбор восстановился");
        check(!g_fallback, "в простой режим не сорвались");
        printf("      сбоев %u, пакетов %u\n", g_info.syncErr, g_info.packets);
    }

    printf("9. Долгий поток мусора уводит в простой режим\n");
    startRush();
    for (int i = 0; i < 400; ++i) { g_ticks += 1; rushByte(0x55); }
    check(g_fallback, "драйвер просит простой режим");

    printf("10. Ползунок скорости указателя\n");
    long slow = 0, mid = 0, fast = 0;
    for (int sp = 1; sp <= 5; sp += 2) {
        startRush();
        g_prefs.tpSpeed = sp;
        feed(TRACE_ONE, sizeof(TRACE_ONE));
        Sum r = drain();
        long path = (r.dx < 0 ? -r.dx : r.dx) + (r.dy < 0 ? -r.dy : r.dy);
        if (sp == 1) slow = path; else if (sp == 3) mid = path; else fast = path;
    }
    check(slow < mid && mid < fast, "чем больше ползунок, тем длиннее ход");
    check(fast > slow * 3, "на краях разница заметная");
    printf("      ход: 1 - %ld, 3 - %ld, 5 - %ld\n", slow, mid, fast);

    printf("11. Прокрутка двумя пальцами: скорость и направление\n");
    startRush();
    g_prefs.tpScroll = 1;
    feed(TRACE_TWO, sizeof(TRACE_TWO));
    long z1 = drain().dz;
    startRush();
    g_prefs.tpScroll = 5;
    feed(TRACE_TWO, sizeof(TRACE_TWO));
    long z5 = drain().dz;
    startRush();
    g_prefs.tpScroll = 5; g_prefs.tpNatural = true;
    feed(TRACE_TWO, sizeof(TRACE_TWO));
    long zn = drain().dz;
    check((z5 < 0 ? -z5 : z5) > (z1 < 0 ? -z1 : z1), "на пятёрке прокрутка быстрее");
    check(zn == -z5, "обратная прокрутка меняет знак");
    printf("      шагов: 1 - %ld, 5 - %ld, обратная - %ld\n", z1, z5, zn);

    printf("12. Перетаскивание касанием\n");
    startRush();
    feed(TRACE_TAP, sizeof(TRACE_TAP));
    drain();
    g_ticks += 100;
    feed(TRACE_ONE, 6 * 10);
    drain();
    check(g_left, "после касания палец держит левую кнопку");
    startRush();
    g_prefs.tpDrag = false;
    feed(TRACE_TAP, sizeof(TRACE_TAP));
    drain();
    g_ticks += 100;
    feed(TRACE_ONE, 6 * 10);
    drain();
    check(!g_left, "когда выключено, кнопка не держится");

    if (g_fails) { printf("\nПРОВЕРОК НЕ ПРОШЛО: %d\n", g_fails); return 1; }
    printf("\nВСЕ ПРОВЕРКИ ПРОЙДЕНЫ\n");
    return 0;
}
