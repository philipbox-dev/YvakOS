// ЫвакОС - таблицы разделов: GPT, MBR (с расширенными разделами) и "флешка

#pragma once
#include "../types.h"

namespace yvak::part {
struct Part {
    int  dev;
    int  index;
    yvak::u64 first, count;
    int  fs;
    bool esp;
    bool yvak;
    char name[40];
};

constexpr int MAX_PARTS = 32;

int scan(int dev, Part* out, int max);
const char* tableName(int dev);
}
