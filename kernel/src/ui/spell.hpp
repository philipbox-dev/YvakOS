// ЫвакОС - орфография в текстовых полях: волна под словом и подсказки по правой кнопке.
// Сами словари и поиск в lib/spell.hpp.
#pragma once
#include "../lib/spell.hpp"

namespace yvak::ui::spelling {
inline bool enabled = true;

// Словари распаковываются при первом обращении. nullptr - не вышло.
const spell::Dicts* dicts();

// Слова, которые добавил человек: по одному в строке. save зовётся после каждого нового.
void setOwn(const char* text, int len);
void setSave(void (*save)(const char* text, int len));
void addOwn(const spell::Word& w);
}
