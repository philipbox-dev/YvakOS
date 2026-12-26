// Сочетания клавиш: разбор строки, запись обратно, сверка с нажатием, таблица действий.
#include "desk/hotkeys.hpp"
#include <cstdio>
#include <cstring>

using namespace yvak;
using namespace yvak::keyboard;
using namespace yvak::desk::hotkeys;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static bool rt(const char* in, const char* want) {
    Combo c;
    if (!parse(in, c)) return false;
    char out[64]; format(c, out, sizeof out);
    if (strcmp(out, want)) { printf("  %s -> %s, ждали %s\n", in, out, want); return false; }
    return true;
}

int main() {
    // Разбор и запись: порядок модификаторов всегда Ctrl, Alt, Shift, Win.
    CHECK(rt("Ctrl+Alt+T", "Ctrl+Alt+T"));
    CHECK(rt("alt+ctrl+t", "Ctrl+Alt+T"));
    CHECK(rt("Win+E", "Win+E"));
    CHECK(rt("Meta+Space", "Win+Пробел"));
    CHECK(rt("Win+Пробел", "Win+Пробел"));
    CHECK(rt("Ctrl+Shift+Esc", "Ctrl+Shift+Esc"));
    CHECK(rt("PrtSc", "PrtSc"));
    CHECK(rt("Shift+Print", "Shift+PrtSc"));
    CHECK(rt("F12", "F12"));
    CHECK(rt("Win+PgDn", "Win+PgDn"));
    CHECK(rt("Ctrl+Alt+Del", "Ctrl+Alt+Del"));
    CHECK(rt("Win+5", "Win+5"));

    Combo c;
    CHECK(!parse("", c));
    CHECK(!parse("Ctrl+", c));
    CHECK(!parse("Ctrl+Alt", c));          // одни модификаторы не сочетание
    CHECK(!parse("Ctrl+Ы", c));            // только латиница: клавиша, а не буква раскладки
    CHECK(!parse("Hyper+A", c));

    // Нажатие сверяется без учёта регистра буквы.
    parse("Ctrl+Shift+T", c);
    CHECK(matches(c, 't', M_CTRL | M_SHIFT));
    CHECK(matches(c, 'T', M_CTRL | M_SHIFT));
    CHECK(!matches(c, 't', M_CTRL));
    CHECK(!matches(c, 't', M_CTRL | M_SHIFT | M_ALT));

    // Список сочетаний через точку с запятой: ";" пустое значение значит "нет".
    Combo list[MAX_PER_ACTION];
    CHECK(parseList("Ctrl+Alt+T; Win+T", list) == 2);
    CHECK(list[1].key == 't' && list[1].mods == M_SUPER);
    CHECK(parseList("-", list) == 0);
    char out[96];
    formatList(list, parseList("Win+L;Ctrl+Alt+L", list), out, sizeof out);
    CHECK(!strcmp(out, "Win+L; Ctrl+Alt+L"));

    // Таблица действий: у каждого есть имя и сочетание по умолчанию, id не повторяются,
    // а сочетания по умолчанию не пересекаются между действиями.
    CHECK(actionCount() >= 12);
    for (int i = 0; i < actionCount(); ++i) {
        const Action& a = actionAt(i);
        CHECK(a.id && a.id[0] && a.name && a.name[0]);
        Combo d[MAX_PER_ACTION];
        CHECK(parseList(a.defaults, d) >= 0);
        for (int j = 0; j < i; ++j) CHECK(strcmp(a.id, actionAt(j).id));
        for (int j = 0; j < actionCount(); ++j) {
            if (j == i) continue;
            Combo e[MAX_PER_ACTION];
            int ne = parseList(actionAt(j).defaults, e), nd = parseList(a.defaults, d);
            for (int x = 0; x < nd; ++x) for (int y = 0; y < ne; ++y) CHECK(!(d[x].key == e[y].key && d[x].mods == e[y].mods));
        }
    }
    CHECK(findAction("terminal") >= 0 && findAction("нет такого") < 0);

    if (!fails) printf("hotkeys: ok\n");
    return fails ? 1 : 0;
}
