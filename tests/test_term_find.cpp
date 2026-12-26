// Терминал: поиск по выводу, слово и ссылка под курсором.
#include "desk/term_find.hpp"
#include <cstdio>
#include <string>

using namespace yvak::desk::termfind;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

int main() {
    std::u32string s = U"Ошибка: файл /home/phil/отчёт.txt не найден, ОШИБКА";
    auto at = [&](int i) { return (Cp)s.at((size_t)i); };
    int n = (int)s.size();
    const Cp q[] = { 0x43E, 0x448, 0x438 };                 // "оши"
    CHECK(match(at, n, q, 3, 0) == 0);
    int second = match(at, n, q, 3, 1);
    CHECK(second > 10 && match(at, n, q, 3, second + 1) == -1);
    CHECK(match(at, n, q, 0, 0) == -1);

    int a, b;
    CHECK(word(at, n, (int)s.find(U"phil"), a, b) && s.substr((size_t)a, (size_t)(b - a)) == U"/home/phil/отчёт.txt");
    CHECK(!word(at, n, (int)s.find(U' '), a, b));
    CHECK(!word(at, n, n, a, b) && !word(at, n, -1, a, b));

    s = U"смотри (https://yvak.ru/os), дальше http://a";
    n = (int)s.size();
    CHECK(link(at, n, 12, a, b) && s.substr((size_t)a, (size_t)(b - a)) == U"https://yvak.ru/os");
    CHECK(!link(at, n, 2, a, b));
    CHECK(!link(at, n, 7, a, b));                            // открывающая скобка
    CHECK(link(at, n, n - 1, a, b) && a == n - 8 && b == n);
    s = U"http://"; n = 7;
    CHECK(!link(at, n, 3, a, b));

    if (!fails) printf("term_find: ok\n");
    return fails ? 1 : 0;
}
