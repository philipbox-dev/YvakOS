// ЫвакОС - минимальный разбор таблицы разделов GPT.
// Нужен, чтобы найти собственный раздел ЫвакОС (по имени "YVAK") и хранить в нём
// персистентную ФС, не трогая ESP с загрузчиком.
#pragma once
#include "../types.h"

namespace yvak::gpt {

struct Part {
    yvak::u64 firstLba;
    yvak::u64 lastLba;   // включительно
    bool      valid;
};

// Прочитать GPT с текущего blk-устройства. false - если GPT нет/ошибка.
bool init();

// Найти раздел по имени (UTF-16LE в GPT). Сравнение по ASCII-префиксу.
Part findByName(const char* name);

} // namespace yvak::gpt
