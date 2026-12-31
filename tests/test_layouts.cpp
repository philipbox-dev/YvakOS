// Раскладки: старые США и русская не изменились, Caps, AltGr, акценты, сочетания, список.
#include "drivers/layouts.hpp"
#include <cstdio>
#include <cstring>
#include <set>
#include <string>

using namespace yvak;
using namespace yvak::keyboard::layouts;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

constexpr int N = 0x59;
#include "old_layouts.inc"

static bool oldLetter(u32 c) { return (c >= 'a' && c <= 'z') || (c >= 0x430 && c <= 0x44F) || c == 0x451; }

static void sameAsBefore(const char* id, const u32* lower, const u32* upper) {
    const Layout& l = get(find(id));
    for (int code = 2; code < N; ++code) {
        if (lower[code] < ' ' || code == 0x37) continue;
        for (int shift = 0; shift < 2; ++shift) for (int caps = 0; caps < 2; ++caps) {
            const bool up = shift != (caps && oldLetter(lower[code]));
            const u32 want = up ? upper[code] : lower[code], got = symbol(l, (u8)code, shift, caps);
            if (want != got) { printf("  %s: код %02x shift %d caps %d: было %x, стало %x\n", id, code, shift, caps, want, got); ++fails; }
        }
    }
}

static const Layout& L(const char* id) { return get(find(id)); }

int main() {
    sameAsBefore("us", us_lower, us_upper);
    sameAsBefore("ru", ru_lower, ru_upper);

    std::set<std::string> ids;
    for (int i = 0; i < count(); ++i) {
        const Layout& l = get(i);
        CHECK(ids.insert(l.id).second);
        CHECK(strlen(l.code) == 2 && l.name[0]);
        CHECK(l.decimal == '.' || l.decimal == ',' || l.decimal == 0x66B);
        int letters = 0;
        for (int k = 0; k < KEYS; ++k) letters += l.at[k][0] > ' ';
        CHECK(letters >= 46);
    }
    CHECK(count() >= 60);

    // Немецкая: Z и Y поменялись, AltGr даёт евро и собаку, Caps на ß и цифрах не трогает лишнего.
    CHECK(symbol(L("de"), 0x15, PLAIN, false) == 'z');
    CHECK(symbol(L("de"), 0x10, ALTGR, false) == '@');
    CHECK(symbol(L("de"), 0x12, ALTGR, false) == 0x20AC);
    CHECK(symbol(L("de"), 0x03, PLAIN, true) == '2');
    CHECK(shortcut(L("de"), 0x15, 'y') == 'z');
    // Клавиша у левого Shift на европейских клавиатурах.
    CHECK(symbol(L("de"), 0x56, PLAIN, false) == '<');
    // Французская: Win+1 остаётся на первой клавише, Ctrl+A на своей букве.
    CHECK(symbol(L("fr"), 0x02, PLAIN, false) == '&');
    CHECK(shortcut(L("fr"), 0x02, '1') == '1');
    CHECK(shortcut(L("fr"), 0x10, 'q') == 'a');
    // Русская: сочетания по местам США.
    CHECK(shortcut(L("ru"), 0x2E, 'c') == 'c');
    // Чешская: на двойке ě, с Shift цифра, с Caps большая буква.
    CHECK(symbol(L("cz"), 0x03, PLAIN, false) == 0x11B);
    CHECK(symbol(L("cz"), 0x03, SHIFTED, false) == '2');
    CHECK(symbol(L("cz"), 0x03, PLAIN, true) == 0x11A);
    // Турецкая: i с точкой и без.
    CHECK(symbol(L("tr"), 0x17, PLAIN, false) == 0x131 && symbol(L("tr"), 0x17, PLAIN, true) == 'I');
    CHECK(symbol(L("tr"), 0x28, PLAIN, false) == 'i' && symbol(L("tr"), 0x28, PLAIN, true) == 0x130);
    // Украинская и казахская буквы на местах.
    CHECK(symbol(L("ua"), 0x1F, PLAIN, false) == 0x456);
    CHECK(symbol(L("kz"), 0x03, PLAIN, false) == 0x4D9);

    u32 first = 0;
    const u32 acute = DEAD_FIRST + 1, dia = DEAD_FIRST + 7;
    CHECK(dead(symbol(L("es"), 0x28, PLAIN, false)) && dead(symbol(L("us-intl"), 0x28, PLAIN, false)));
    CHECK(compose(acute, 'e', first) == 0xE9 && !first);
    CHECK(compose(dia, 'U', first) == 0xDC && !first);
    CHECK(compose(acute, ' ', first) == '\'' && !first);
    CHECK(compose(acute, acute, first) == 0xB4 && !first);
    CHECK(compose(acute, 'q', first) == 'q' && first == '\'');
    CHECK(compose(acute, dia, first) == '"' && first == '\'');
    CHECK(compose(DEAD_LAST, 'l', first) == 0x142 && !first);
    CHECK(compose(0, 'q', first) == 'q' && !first);

    int list[4]; char out[32];
    CHECK(parseList("us,ru", list, 4) == 2 && list[0] == find("us") && list[1] == find("ru"));
    CHECK(parseList(" ru, нет,ru,de ,us,fr,it", list, 4) == 4 && list[3] == find("fr"));
    CHECK(parseList("", list, 4) == 0 && parseList(nullptr, list, 4) == 0);
    parseList("us,ru-phonetic", list, 4);
    formatList(list, 2, out, sizeof out); CHECK(!strcmp(out, "us,ru-phonetic"));
    formatList(list, 2, out, 8); CHECK(!strcmp(out, "us"));
    CHECK(find("u") < 0 && find("usa") < 0 && find("") < 0);
    CHECK(symbol(L("us"), 0xFF, 3, true) == 0);

    if (!fails) printf("раскладки: ок (%d)\n", count());
    return fails != 0;
}
