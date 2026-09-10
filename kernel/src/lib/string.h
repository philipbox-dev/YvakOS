// ЫвакОС - минимальная freestanding-реализация строковых/память функций.
// Компилятор может сам генерировать вызовы memcpy/memset/memmove/memcmp,
// поэтому они обязаны существовать в ядре.
#pragma once
#include "../types.h"

extern "C" {
void* memcpy(void* dst, const void* src, yvak::usize n);
void* memset(void* dst, int value, yvak::usize n);
void* memmove(void* dst, const void* src, yvak::usize n);
int   memcmp(const void* a, const void* b, yvak::usize n);
yvak::usize strlen(const char* s);
}
