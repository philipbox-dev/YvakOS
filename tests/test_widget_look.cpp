// Оформление виджета: запись и чтение, временный вид по дате, пресеты, разбор цвета.
#include "desk/widget_look.hpp"
#include <cstdio>
#include <cstring>

namespace yvak::ui {
Color mix(Color a, Color b, u32 t) {
    u32 it = 255 - t, r = 0;
    for (int sh = 0; sh < 32; sh += 8) r |= ((((a >> sh) & 255) * it + ((b >> sh) & 255) * t) / 255) << sh;
    return r;
}
}
using namespace yvak::desk;
using yvak::ui::Color;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static bool samePart(const LookPart& a, const LookPart& b) {
    return a.text == b.text && a.bg == b.bg && a.accent == b.accent && a.opacity == b.opacity && a.frame == b.frame && a.shadow == b.shadow;
}

int main() {
    Color c = 0;
    CHECK(parseColor("#1a2B3c", 7, c) && c == 0xFF1A2B3C);
    CHECK(parseColor("ffffff", 6, c) && c == 0xFFFFFFFF);
    CHECK(!parseColor("#12345", 6, c));
    CHECK(!parseColor("#zz0000", 7, c));

    WidgetLook l;
    l.base.text = 0xFF102030; l.base.bg = 0xFFF0E0D0; l.base.opacity = 70; l.base.frame = 0; l.base.shadow = 1;
    l.temp = presetPart(PRESET_NEWYEAR); l.until = 20270101;
    l.seconds = 1; l.date = 0;
    char buf[512];
    int n = formatLook(l, buf, sizeof buf);
    CHECK(n > 0 && (int)strlen(buf) == n);
    WidgetLook r;
    parseLook(buf, r);
    CHECK(samePart(l.base, r.base));
    CHECK(samePart(l.temp, r.temp));
    CHECK(r.until == 20270101 && r.seconds == 1 && r.date == 0 && r.hours12 == -1);

    CHECK(&activePart(r, 20261231) == &r.temp);
    CHECK(&activePart(r, 20270101) == &r.temp);
    CHECK(&activePart(r, 20270102) == &r.base);

    // Мусор не роняет и не даёт значений.
    WidgetLook g;
    parseLook("text=#nothex;;=5;op=999;frame=7;bad;sec", g);
    CHECK(g.base.text == 0 && g.base.opacity == 100 && g.base.frame == 1 && g.seconds == -1);
    parseLook(nullptr, g);
    CHECK(!g.base.any());
    // Временный вид без срока выбрасывается.
    parseLook("t.text=#ffffff;", g);
    CHECK(!g.temp.any());

    // Тесный буфер: строка обрезается, но остаётся строкой.
    char tiny[8];
    formatLook(l, tiny, sizeof tiny);
    CHECK(strlen(tiny) < sizeof tiny);

    yvak::ui::Theme t{};
    t.card = 0xFF808080; t.text = 0xFF000000;
    applyLook(t, presetPart(PRESET_BARE));
    CHECK((t.card >> 24) == 0 && t.text == 0xFF000000);
    yvak::ui::Theme t2{};
    applyLook(t2, presetPart(PRESET_CONTRAST));
    CHECK(t2.text == 0xFFFFFFFF && t2.ink == 0xFFFFFFFF && t2.card == 0xFF000000);
    CHECK(!presetPart(PRESET_THEME).any());

    CHECK(addDays(20261231, 1) == 20270101);
    CHECK(addDays(20240228, 1) == 20240229);
    CHECK(addDays(20230228, 1) == 20230301);
    CHECK(addDays(20261111, 30) == 20261211);
    CHECK(daysInMonth(2000, 2) == 29 && daysInMonth(1900, 2) == 28);

    if (!fails) printf("widget_look: ok\n");
    return fails ? 1 : 0;
}
