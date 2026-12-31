// ЫвакОС - часы реального времени (CMOS RTC, порты 0x70/0x71).
#pragma once
#include "../types.h"

namespace yvak::rtc {
struct DateTime {
    int year;
    int month;
    int day;
    int hour;
    int minute;
    int second;
    int weekday;
};

DateTime now();
const char* monthNameNom(int m);
const char* weekdayShort(int w);

// Секунды и миллисекунды UTC от 2000 года. Часы на плате читаются раз в пять минут,
// между чтениями идёт счётчик тиков.
yvak::u64 epoch();
yvak::u64 utcMs();
// Точное время из сети (net/ntp): дальше часы идут от него. На плату не записывается.
void correct(yvak::u64 trueUtcMs);
// На сколько часы переводили с загрузки. Кто запомнил время старта и считает от него сам
// (программы Linux, JavaScript), прибавляет это, иначе после перевода отстанет.
yvak::i64 shiftMs();
DateTime fromEpoch(yvak::u64 secs);
yvak::u64 toEpoch(const DateTime& t);
// тик-так
void setTzOffset(int minutes);
int  tzOffset();

DateTime local();
DateTime localFromEpoch(yvak::u64 secs);

void setLocal(const DateTime& t);
int  daysInMonth(int year, int month);
int  weekdayOf(int year, int month, int day);
const char* monthName(int m);
const char* weekdayName(int w);
}
