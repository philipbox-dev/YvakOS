// ЫвакОС - "Новый год": отсчёт на весь экран, см. newyear_show.hpp.
#pragma once
#include "../types.h"

namespace yvak::desk {
// Зовётся из главного цикла: сам открывает отсчёт в 23:40 по Москве, если его ждут.
void newyearTick();
// Отсчёт на экране или вот-вот начнётся: не гасить, не блокировать, не показывать уведомления.
bool newyearBusy();
bool newyearScreen();                // именно на экране
}
