// ЫвакОС - формат своего виджета (desk/ywidget.hpp): запись и разбор сходятся, подстановки
// и полоски считают то, что надо, мусор в файле не ломает разбор.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <memory>
#include "desk/ywidget.hpp"

using namespace yvak;
using namespace yvak::desk::yw;

static void roundTrip() {
    auto d = std::make_unique<Doc>();
    std::strcpy(d->name, "Мои часы");
    d->w = 320; d->h = 200; d->card = false; d->bg = 0x80102030u;
    d->e[d->n++] = fresh(T_TEXT, 10, 20);
    d->e[0].color = 0xFFFF0000u; d->e[0].align = A_CENTER; d->e[0].bold = true; d->e[0].size = 48;
    d->e[d->n++] = fresh(T_BAR, 10, 90);
    d->e[1].source = S_MEM;
    d->e[d->n++] = fresh(T_BUTTON, 10, 130);
    static char buf[8192];
    int len = write(*d, buf, sizeof(buf));
    assert(len > 0 && (int)std::strlen(buf) == len);
    auto back = std::make_unique<Doc>();
    assert(parse(buf, len, *back));
    assert(!std::strcmp(back->name, "Мои часы"));
    assert(back->w == 320 && back->h == 200 && !back->card && back->bg == 0x80102030u);
    assert(back->n == 3);
    assert(back->e[0].type == T_TEXT && back->e[0].x == 10 && back->e[0].y == 20);
    assert(back->e[0].color == 0xFFFF0000u && back->e[0].align == A_CENTER && back->e[0].bold && back->e[0].size == 48);
    assert(!std::strcmp(back->e[0].text, "{время}"));
    assert(back->e[1].type == T_BAR && back->e[1].source == S_MEM);
    assert(back->e[2].type == T_BUTTON && !std::strcmp(back->e[2].arg, "files"));
}

static void junkIsIgnored() {
    const char* t = "# комментарий\nname = Мусор\nsize=99999x5\nwhat=ever\n[nonsense]\nx=5\n[rect]\nx=abc\ny=7\n\r\n";
    auto d = std::make_unique<Doc>();
    assert(parse(t, (int)std::strlen(t), *d));
    assert(!std::strcmp(d->name, "Мусор"));
    assert(d->w == MAX_SIDE && d->h == MIN_SIDE);
    assert(d->n == 1 && d->e[0].type == T_RECT && d->e[0].y == 7 && d->e[0].x == 0);
}

static void tooManyElements() {
    static char buf[16384];
    int k = 0;
    k += std::sprintf(buf + k, "name=Много\n");
    for (int i = 0; i < MAX_ELEMS + 10; ++i) k += std::sprintf(buf + k, "[circle]\nx=%d\n", i);
    auto d = std::make_unique<Doc>();
    assert(parse(buf, k, *d));
    assert(d->n == MAX_ELEMS);
}

static void placeholders() {
    Values v;
    v.hour = 7; v.minute = 5; v.second = 9; v.day = 2; v.month = 12; v.year = 2026;
    v.cpu = 42; v.user = "test"; v.weekdayName = "среда"; v.monthName = "декабря";
    char out[128];
    expand("{время}:{секунды} {date} {цп}% {user} {день} {месяц}, {weekday} {непонятно} {", v, out, sizeof(out));
    assert(!std::strcmp(out, "07:05:09 02.12.2026 42% test 2 декабря, среда {непонятно} {"));
    char tiny[6];
    expand("{время} и дальше", v, tiny, sizeof(tiny));
    assert(std::strlen(tiny) == 5);
}

static void sources() {
    Values v;
    v.cpu = 150; v.second = 30; v.hour = 12; v.minute = 0; v.month = 1; v.day = 1;
    assert(sourceValue(S_CPU, v) == 1000);
    assert(sourceValue(S_SECOND, v) == 500);
    assert(sourceValue(S_DAY, v) == 500);
    assert(sourceValue(S_YEAR, v) == 0);
    assert(sourceValue(S_NONE, v) == 0);
}

int main() {
    roundTrip();
    junkIsIgnored();
    tooManyElements();
    placeholders();
    sources();
    std::puts("test_ywidget: ok");
}
