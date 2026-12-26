// ЫвакОС - минимальный разбор таблицы разделов GPT.

#pragma once
#include "../types.h"

namespace yvak::gpt {
struct Part {
    yvak::u64 firstLba;
    yvak::u64 lastLba;
    bool      valid;
};

bool init();

Part findByName(const char* name);
}
