// ЫвакОС - модель терминала: сетка символов с историей прокрутки.

#pragma once
#include "../types.h"

namespace yvak::term {
constexpr int MAX_COLS = 256;
constexpr int MAX_LINES = 3000;

// C_RED и C_BLUE - цвета знака ЫвакОС (логотип в neofetch); C_RED в отличие от
// C_ERROR не считается ошибкой команды.
enum Color : yvak::u8 { C_NORMAL = 0, C_ACCENT, C_DIM, C_ERROR, C_OK, C_WARN, C_INFO, C_BOLD, C_RED, C_BLUE };

// Метка цвета в тексте: байт COLOR_MARK и за ним '0' + цвет. Оболочка пишет такие
// метки в свою историю, чтобы при перерисовке (вкладки, ширина окна) цвета не терялись.
constexpr char COLOR_MARK = 0x0E;

struct Cell { yvak::u32 cp; yvak::u8 attr; };

// Картинка в выводе: символ из частной области в левом верхнем углу, окно терминала рисует
// на его месте знак Ывак Inc. размером IMAGE_COLS x IMAGE_ROWS ячеек (neofetch).
constexpr yvak::u32 IMAGE_BRAND = 0xF8F0;
constexpr int IMAGE_COLS = 24, IMAGE_ROWS = 8;

void init();
void resize(int cols);
int  cols();
void clear();
void putChar(yvak::u32 cp);
void print(const char* utf8);
void printN(const char* utf8, int n);
void setColor(yvak::u8 c);
yvak::u8 color();

int  lineCount();
const Cell* line(int i, int& len);
int  cursorCol();
yvak::u64 version();
}
