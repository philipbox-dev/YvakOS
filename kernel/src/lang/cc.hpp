// ЫвакОС - ЫвакCC: компилятор Си, работающий прямо в ядре. Из исходника сразу
// получается машинный код x86-64, который запускается как обычная программа кольца 3.

#pragma once
#include "../types.h"

namespace yvak::cc {
using Out = void (*)(const char*);

struct Options {
    // Для проверок на хосте: адрес функции long(long n, long a, long b, long c, long d, long e),
    // которой уходят системные вызовы вместо int 0x80. Ноль - обычная сборка для ЫвакОС.
    yvak::u64 hostSyscall = 0;
};

bool check(const char* src, Out out);

bool compile(const char* src, yvak::u8** outBuf, yvak::u64* outSize, Out errOut);

bool compileEx(const char* src, const Options& opt, yvak::u8** outBuf, yvak::u64* outSize, Out errOut);
}
