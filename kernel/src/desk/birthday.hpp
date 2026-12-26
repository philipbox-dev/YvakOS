// ЫвакОС - арифметика дня рождения. Отдельно ради теста без ядра.
#pragma once

namespace yvak::desk {
struct Birthday { int day = 0, month = 0, year = 0; };   // year 0: без года, это нормально

inline int bdayDaysInMonth(int year, int month) {
    static const int DAYS[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return month == 2 && leap ? 29 : DAYS[month - 1];
}

// "25.12" или "25.12.1999". Всё остальное: не дата.
inline bool parseBirthday(const char* s, Birthday& out) {
    int part[3] = {}, n = 0, digits = 0;
    for (; *s; ++s) {
        if (*s >= '0' && *s <= '9') { part[n] = part[n] * 10 + (*s - '0'); if (++digits > 4) return false; continue; }
        if (*s != '.' || !digits || n == 2) return false;
        ++n;
        digits = 0;
    }
    if (n < 1 || !digits) return false;
    Birthday b{ part[0], part[1], n == 2 ? part[2] : 0 };
    if (b.month < 1 || b.month > 12 || b.day < 1) return false;
    if (b.day > bdayDaysInMonth(2000, b.month)) return false;
    if (n == 2 && (b.year < 1900 || b.year > 2200)) return false;
    out = b;
    return true;
}

inline int bdayDayOfYear(int year, int month, int day) {
    int n = day;
    for (int m = 1; m < month; ++m) n += bdayDaysInMonth(year, m);
    return n;
}

// 29 февраля в обычный год празднуем 28-го: сдвигать на март обиднее.
inline int bdayDayThisYear(const Birthday& b, int year) {
    return b.month == 2 && b.day == 29 && bdayDaysInMonth(year, 2) == 28 ? 28 : b.day;
}

inline int daysUntilBirthday(const Birthday& b, int year, int month, int day) {
    int today = bdayDayOfYear(year, month, day);
    int mine = bdayDayOfYear(year, b.month, bdayDayThisYear(b, year));
    if (mine >= today) return mine - today;
    int inYear = bdayDayOfYear(year, 12, 31);
    return inYear - today + bdayDayOfYear(year + 1, b.month, bdayDayThisYear(b, year + 1));
}

// Сам возраст нигде не показываем, важно только, круглая ли дата.
inline bool isJubilee(const Birthday& b, int year) {
    return b.year && year > b.year && (year - b.year) % 10 == 0;
}
}
