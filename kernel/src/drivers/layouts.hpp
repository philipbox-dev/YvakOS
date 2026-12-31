// ЫвакОС - раскладки клавиатуры: какой знак даёт клавиша и как складываются акценты.
// Здесь нет ничего от ядра, проверяется на хосте (tests/test_layouts.cpp). Таблицы создаёт
// tools/genlayouts.py, нажатиями ведает keyboard.cpp.
#pragma once
#include "../types.h"

namespace yvak::keyboard::layouts {
constexpr int KEYS = 48;                      // печатные клавиши, у каждой четыре знака
constexpr yvak::u16 DEAD_FIRST = 0xF700, DEAD_LAST = 0xF711;
enum Level { PLAIN = 0, SHIFTED = 1, ALTGR = 2 };   // ALTGR | SHIFTED - вместе

struct Layout {
    const char* id;                           // имя в настройке: "ru", "de"
    const char* code;                         // две буквы на панели задач
    const char* name;
    bool latin;                               // сочетания (Ctrl+C) берут букву из самой раскладки
    bool altGr;                               // правый Alt даёт третий знак
    yvak::u16 decimal;                        // точка или запятая на цифровом блоке
    yvak::u64 caps;                           // клавиши, где Caps Lock работает как Shift
    yvak::u16 at[KEYS][4];
};

int count();
const Layout& get(int i);
int find(const char* id, int len = -1);       // -1, если такой нет

// Знак клавиши (скан-код набора 1). Мёртвая клавиша даёт число DEAD_FIRST..DEAD_LAST.
yvak::u32 symbol(const Layout& l, yvak::u8 code, int level, bool caps);
// Какой клавишей считать её в сочетаниях: us - знак этого места в раскладке США.
yvak::u16 shortcut(const Layout& l, yvak::u8 code, yvak::u16 us);

inline bool dead(yvak::u32 cp) { return cp >= DEAD_FIRST && cp <= DEAD_LAST; }
yvak::u32 accent(yvak::u32 dead);             // знак самого акцента, для показа и пробела
// Буква после мёртвой клавиши. first не ноль, если сложить нельзя: тогда печатаются оба.
yvak::u32 compose(yvak::u32 dead, yvak::u32 cp, yvak::u32& first);

// Список из настройки "us,ru,de": сколько разобрано, повторы и незнакомые пропускаются.
int parseList(const char* s, int* out, int max);
void formatList(const int* list, int n, char* out, int cap);
}
