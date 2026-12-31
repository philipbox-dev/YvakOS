// ЫвакОС - журнал ядра (dmesg).

#pragma once
#include "../types.h"

namespace yvak::klog {
void init();

void f(const char* fmt, ...);
void vf(const char* fmt, __builtin_va_list args);
void puts(const char* s);
void hexdump(const char* title, const void* data, int len);
const char* text();
yvak::u64 version();
// Для постоянного журнала: сколько байт записано с запуска, и копия того, что
// появилось после from. lost - сколько успело вытесниться из кольца. Возвращает длину.
yvak::u64 total();
yvak::u32 copySince(yvak::u64 from, char* out, yvak::u32 cap, yvak::u64& lost);
}
