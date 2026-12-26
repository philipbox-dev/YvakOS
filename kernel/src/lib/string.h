// ЫвакОС - минимальная freestanding-реализация строковых/память функций.

#pragma once
#include "../types.h"

extern "C" {
void* memcpy(void* dst, const void* src, yvak::usize n);
void* memset(void* dst, int value, yvak::usize n);
void* memmove(void* dst, const void* src, yvak::usize n);
int   memcmp(const void* a, const void* b, yvak::usize n);
yvak::usize strlen(const char* s);
int   strcmp(const char* a, const char* b);
int   strncmp(const char* a, const char* b, yvak::usize n);
}
