// ЫвакОС - реестр установленных/доступных программ.
#pragma once
#include "../types.h"

namespace yvak::program {

struct Prog {
    const char* name;
    const yvak::u8* data;
    yvak::u64 size;
    bool installed;     // прошла ли "установку"
};

void registerProg(const char* name, const yvak::u8* data, yvak::u64 size);
int  count();
Prog* get(int i);
Prog* find(const char* name);
void setInstalled(int i);

} // namespace yvak::program
