// ЫвакОС - часы реального времени (CMOS RTC, порты 0x70/0x71).
#pragma once
#include "../types.h"

namespace yvak::rtc {

struct DateTime {
    int year;      // полный год, напр. 2026
    int month;     // 1..12
    int day;       // 1..31
    int hour;      // 0..23
    int minute;    // 0..59
    int second;    // 0..59
    int weekday;   // 0=воскресенье .. 6=суббота
};

DateTime now();                 // прочитать текущие дату/время из CMOS
const char* monthName(int m);   // название месяца (1..12) по-русски
const char* weekdayName(int w); // название дня недели (0..6) по-русски

} // namespace yvak::rtc
