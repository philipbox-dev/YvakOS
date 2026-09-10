// ЫвакОС - реализация чтения CMOS RTC.
//
// Регистры CMOS читаются через индекс-порт 0x70 и данные 0x71. Время может быть
// в BCD или двоичном виде, в 12- или 24-часовом формате - определяем по регистру B.
// Чтобы не поймать "полуобновлённое" значение, читаем дважды и сравниваем.
#include "rtc.hpp"
#include "../io.h"

namespace yvak::rtc {

using namespace yvak::io;
using yvak::u8;

namespace {

u8 readReg(u8 reg) {
    outb(0x70, (u8)(reg | 0x80));   // бит 0x80 - заодно держим NMI выключенным
    return inb(0x71);
}

bool updating() {
    outb(0x70, 0x8A);
    return inb(0x71) & 0x80;        // бит UIP - идёт обновление
}

u8 bcd2bin(u8 v) { return (u8)((v & 0x0F) + ((v >> 4) * 10)); }

// День недели по алгоритму Сакамото (0 = воскресенье).
int dayOfWeek(int y, int m, int d) {
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

} // namespace

DateTime now() {
    u8 sec, min, hr, day, mon, yr;
    u8 lsec, lmin, lhr, lday, lmon, lyr;

    // Двойное чтение до совпадения - защита от обновления в процессе.
    int guard = 0;
    do {
        while (updating() && guard++ < 1000000) {}
        lsec = readReg(0x00); lmin = readReg(0x02); lhr = readReg(0x04);
        lday = readReg(0x07); lmon = readReg(0x08); lyr = readReg(0x09);
        while (updating() && guard++ < 1000000) {}
        sec = readReg(0x00); min = readReg(0x02); hr = readReg(0x04);
        day = readReg(0x07); mon = readReg(0x08); yr = readReg(0x09);
    } while ((sec != lsec || min != lmin || hr != lhr ||
              day != lday || mon != lmon || yr != lyr) && guard++ < 1000000);

    u8 regB = readReg(0x0B);
    bool binary = regB & 0x04;      // 1 = двоичный, 0 = BCD
    bool h24    = regB & 0x02;      // 1 = 24-часовой
    bool pm = false;

    if (!h24 && (hr & 0x80)) { pm = true; hr = (u8)(hr & 0x7F); }

    if (!binary) {
        sec = bcd2bin(sec); min = bcd2bin(min); hr = bcd2bin(hr);
        day = bcd2bin(day); mon = bcd2bin(mon); yr = bcd2bin(yr);
    }
    if (!h24) {                     // перевести 12ч -> 24ч
        if (pm && hr != 12) hr = (u8)(hr + 12);
        else if (!pm && hr == 12) hr = 0;
    }

    DateTime t;
    t.second = sec; t.minute = min; t.hour = hr;
    t.day = day; t.month = mon; t.year = 2000 + yr;
    t.weekday = dayOfWeek(t.year, t.month, t.day);
    return t;
}

const char* monthName(int m) {
    static const char* n[] = { "?", "января", "февраля", "марта", "апреля", "мая", "июня",
                               "июля", "августа", "сентября", "октября", "ноября", "декабря" };
    return (m >= 1 && m <= 12) ? n[m] : "?";
}

const char* weekdayName(int w) {
    static const char* n[] = { "воскресенье", "понедельник", "вторник", "среда",
                               "четверг", "пятница", "суббота" };
    return (w >= 0 && w <= 6) ? n[w] : "?";
}

} // namespace yvak::rtc
