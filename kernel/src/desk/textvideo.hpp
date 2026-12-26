// ЫвакОС - видеоадаптер текстового режима (сборка "Текст").
//
// Как у VGA: программа пишет в буфер клеток "символ + цвет текста + цвет фона",
// а знакогенератор раз в кадр перерисовывает изменившиеся клетки растровым
// шрифтом 8x16 прямо в кадровый буфер. Ни окон, ни композитора, ни сглаживания.
// Настоящего текстового режима у UEFI нет (GOP отдаёт только пиксели), поэтому
// знакогенератор свой - так же делает fbcon у Linux.
#pragma once
#include "../types.h"

namespace yvak::desk::tvideo {

// Палитра EGA: номер цвета 0..15, как в атрибуте VGA.
enum Color : u8 {
    BLACK, BLUE, GREEN, CYAN, RED, MAGENTA, BROWN, GRAY,
    DGRAY, LBLUE, LGREEN, LCYAN, LRED, LMAGENTA, YELLOW, WHITE,
};

struct Cell { u32 cp; u8 fg, bg; };

// Шрифт и сетка. Удвоение выбирается самое крупное, при котором влезает 80x25.
bool init();
int cols();
int rows();
int scale();

void put(int c, int r, u32 cp, u8 fg, u8 bg);
Cell get(int c, int r);
void clear(u8 bg);
// Курсор мыши: клетка рисуется с переставленными цветами. -1 - нет курсора.
void setMouseCell(int c, int r);
// Вывести изменившиеся клетки на экран.
void flush();

// Загрузка текстовой сборки: строки этапов, как самопроверка BIOS, вместо заставки.
void bootStage(const char* stage, int percent);
// Выключение: строка "сохраняю", ждём запись, потом "можно выключать".
void bootFarewell(const char* title, const volatile bool* savingDone);
}
