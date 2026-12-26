#include <cassert>
#include <cstring>
#include <cstdio>
#include "ui/locale.hpp"

int main() {
    struct Entry { const char *ru, *en; };
    static const Entry all[] = {
#include "ui/en.inc"
    };
    const char* prev = "";
    for (auto e : all) {
        assert(*e.en && strcmp(prev,e.ru)<0);
        assert(!strcmp(yvak::ui::locale::lookup(e.ru),e.en));
        auto separators = [](const char* s) {
            int n=0;
            for (; *s; ++s) n += *s=='|';
            return n;
        };
        assert(separators(e.ru)==separators(e.en));
        prev = e.ru;
    }
    assert(!strcmp(yvak::ui::locale::lookup("Загрузки"),"Downloads"));
    assert(!strcmp(yvak::ui::locale::lookup("Удалить|Отмена"),"Delete|Cancel"));
    assert(!strcmp(yvak::ui::locale::lookup("пользователь.txt"),"пользователь.txt"));
    using yvak::ui::locale::lookup;
    using yvak::ui::locale::isPart;
    // Края с пробелами возвращаются как были, второй раз ответ тот же.
    static const char unit[] = " МиБ", left[] = "Осталось ";
    for (int i = 0; i < 2; ++i) { assert(!strcmp(lookup(unit)," MiB")); assert(!strcmp(lookup(left),"Left: ")); }
    // Имена папок из голых слов как кусок не переводятся: из них собирают пути.
    assert(!isPart("Загрузки") && !isPart("/Музыка") && isPart(unit) && isPart(", свободно "));
    std::printf("locale: %zu entries OK\n",sizeof(all)/sizeof(*all));
}
