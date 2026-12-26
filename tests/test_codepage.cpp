// Перекодировка старых русских кодировок в UTF-8 и проверка, что текст уже UTF-8.
#include "lib/codepage.hpp"
#include <cstdio>
#include <cstring>

using namespace yvak;
using namespace yvak::codepage;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static bool conv(const char* bytes, int n, Encoding e, const char* want) {
    char out[256];
    int k = toUtf8((const u8*)bytes, n, e, out, sizeof out);
    out[k < 0 ? 0 : k] = 0;
    if (k < 0 || strcmp(out, want)) { printf("  вышло [%s] ждали [%s]\n", out, want); return false; }
    return true;
}

int main() {
    // "Привет, Ёж!" в трёх кодировках.
    CHECK(conv("\xCF\xF0\xE8\xE2\xE5\xF2, \xA8\xE6!", 11, CP1251, "Привет, Ёж!"));
    CHECK(conv("\xF0\xD2\xC9\xD7\xC5\xD4, \xB3\xD6!", 11, KOI8R, "Привет, Ёж!"));
    CHECK(conv("\x8F\xE0\xA8\xA2\xA5\xE2, \xF0\xA6!", 11, CP866, "Привет, Ёж!"));
    // Латиница и переводы строк не трогаются, UTF-8 копируется как есть.
    CHECK(conv("abc\r\n1", 6, CP1251, "abc\r\n1"));
    CHECK(conv("ы", 2, UTF8, "ы"));
    // Не влезает в буфер: обрезается по целому символу.
    char small[5];
    int k = toUtf8((const u8*)"\xCF\xF0\xE8", 3, CP1251, small, sizeof small);
    CHECK(k == 4 && !memcmp(small, "Пр", 4));

    CHECK(isUtf8((const u8*)"Привет", 12));
    CHECK(isUtf8((const u8*)"plain", 5));
    CHECK(!isUtf8((const u8*)"\xCF\xF0\xE8\xE2\xE5\xF2", 6));
    CHECK(!isUtf8((const u8*)"\xD0", 1));           // обрезанный символ
    CHECK(!isUtf8((const u8*)"\xC0\x80", 2));       // слишком длинная запись нуля

    // Угадывание: UTF-8 остаётся, русский однобайтовый текст чаще всего 1251.
    CHECK(guess((const u8*)"Привет", 12) == UTF8);
    CHECK(guess((const u8*)"\xCF\xF0\xE8\xE2\xE5\xF2 \xEC\xE8\xF0", 10) == CP1251);
    CHECK(guess((const u8*)"\xF0\xD2\xC9\xD7\xC5\xD4 \xCD\xC9\xD2", 10) == KOI8R);
    CHECK(utf8Size((const u8*)"\xCF\xF0\xE8", 3, CP1251) == 6);

    CHECK(!strcmp(name(CP1251), "Windows-1251") && !strcmp(name(KOI8R), "KOI8-R"));

    if (!fails) printf("codepage: ok\n");
    return fails ? 1 : 0;
}
