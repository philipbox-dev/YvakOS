// ЫвакОС - печать на сетевой принтер по IPP: окно с просмотром и выбором, очередь работ.
#pragma once
#include "desk.hpp"
#include "../ui/richtext.hpp"

namespace yvak::desk {
// Все данные переходят хозяину окна печати. name - как назвать работу.
void printPdf(Window* owner, u8* pdf, u64 len, const char* name);
void printRich(Window* owner, RichEdit& ed, const char* name);
void printPlain(Window* owner, const char* text, int len, const char* name);
void printImage(Window* owner, const Surface& pic, const char* name);
void printTick();                                          // из цикла стола: итоги законченных работ
}
