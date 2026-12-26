// ЫвакОС - регулярные выражения POSIX (BRE и ERE, как у grep/sed) с расширениями GNU.

#pragma once
#include "../types.h"

namespace yvak::rx {
struct Regex;

enum Flags : yvak::u32 {
    RX_EXTENDED = 1,
    RX_ICASE    = 2,
    RX_LITERAL  = 4,
    RX_WHOLE    = 8,
};

Regex* compile(const char* pattern, yvak::u32 flags, char* err = nullptr, int errCap = 0);
void   destroy(Regex* r);
int    groups(const Regex* r);

bool   search(Regex* r, const char* s, int len, int from, int* caps);
}
