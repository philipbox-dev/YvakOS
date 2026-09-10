// ЫвакОС - текстовая консоль поверх framebuffer (UTF-8, кириллица).
// Работает внутри прямоугольной области (viewport) - например, окна.
#pragma once
#include "types.h"

namespace yvak::console {

// Задать область вывода в пикселях и цвета (0xRRGGBB).
void init(yvak::u64 x, yvak::u64 y, yvak::u64 wpx, yvak::u64 hpx,
          yvak::u32 fgHex = 0xD8D8D8, yvak::u32 bgHex = 0x101418);

void setColors(yvak::u32 fgHex, yvak::u32 bgHex);
void clear();

void putChar(yvak::u32 codepoint);
void print(const char* utf8);
void println(const char* utf8);

void printDec(yvak::u64 value);
void printHex(yvak::u64 value);

} // namespace yvak::console
