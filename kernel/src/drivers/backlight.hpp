// ЫвакОС - яркость подсветки ноутбука через ШИМ встроенной графики Intel.
#pragma once
#include "../types.h"

namespace yvak::backlight {
bool available();
int  get();
void set(int percent);
// Погасить подсветку совсем и вернуть прежнюю яркость (экран блокировки).
void power(bool on);
const char* info();
}
