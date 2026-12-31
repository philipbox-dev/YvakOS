// ЫвакОС - реализация чтения CMOS RTC.

#include "../ui/locale.hpp"
#include "../lib/lock.hpp"
#include "rtc.hpp"
#include "../io.h"
#include "../cpu/pit.hpp"

namespace yvak::rtc {
using namespace yvak::io;
using yvak::u8;

namespace {
u8 readReg(u8 reg) {
    outb(0x70, (u8)(reg | 0x80));
    return inb(0x71);
}

bool updating() {
    outb(0x70, 0x8A);
    return inb(0x71) & 0x80;
}

u8 bcd2bin(u8 v) { return (u8)((v & 0x0F) + ((v >> 4) * 10)); }

int dayOfWeek(int y, int m, int d) {
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}
}

DateTime now() {
    u8 sec, min, hr, day, mon, yr;
    u8 lsec, lmin, lhr, lday, lmon, lyr;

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
    bool binary = regB & 0x04;
    bool h24    = regB & 0x02;
    bool pm = false;

    if (!h24 && (hr & 0x80)) { pm = true; hr = (u8)(hr & 0x7F); }

    if (!binary) {
        sec = bcd2bin(sec); min = bcd2bin(min); hr = bcd2bin(hr);
        day = bcd2bin(day); mon = bcd2bin(mon); yr = bcd2bin(yr);
    }
    if (!h24) {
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
    return (m >= 1 && m <= 12) ? ui::locale::tr(n[m]) : "?";
}

const char* weekdayName(int w) {
    static const char* n[] = { "воскресенье", "понедельник", "вторник", "среда",
                               "четверг", "пятница", "суббота" };
    return (w >= 0 && w <= 6) ? ui::locale::tr(n[w]) : "?";
}

const char* monthNameNom(int m) {
    static const char* n[] = { "?", "январь", "февраль", "март", "апрель", "май", "июнь",
                               "июль", "август", "сентябрь", "октябрь", "ноябрь", "декабрь" };
    return (m >= 1 && m <= 12) ? ui::locale::tr(n[m]) : "?";
}

const char* weekdayShort(int w) {
    static const char* n[] = { "вс", "пн", "вт", "ср", "чт", "пт", "сб" };
    return (w >= 0 && w <= 6) ? ui::locale::tr(n[w]) : "?";
}

namespace {
bool leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
// Время UTC минус время работы, в миллисекундах. Одно число, чтобы читать без замка.
volatile yvak::i64 g_offsetMs = 0;
volatile yvak::u64 g_checkTick = 0;     // когда последний раз читали плату
volatile bool g_synced = false;
volatile yvak::i64 g_shiftMs = 0;       // сколько набежало переводов часов
// Поправка из сети к часам на плате. Есть она - значит, идём по тикам, а плату читаем
// для сверки: она показывает целые секунды, но не теряет тики под нагрузкой.
yvak::i64 g_boardFixMs = 0;
bool g_exact = false;
constexpr yvak::u64 CHECK_S = 300;
constexpr yvak::i64 DRIFT_MS = 2000;
int g_tz = 0;

void writeReg(u8 reg, u8 v) { outb(0x70, (u8)(reg | 0x80)); outb(0x71, v); }
u8 bin2bcd(int v) { return (u8)(((v / 10) << 4) | (v % 10)); }

Lock g_clockLock;

yvak::u64 hz() { return pit::hz() ? pit::hz() : 1000; }
yvak::i64 upMs() { return (yvak::i64)(pit::ticks() * 1000 / hz()); }

void resync() {
    yvak::i64 board = (yvak::i64)toEpoch(now()) * 1000 + g_boardFixMs, up = upMs();
    yvak::i64 drift = board - (g_offsetMs + up);
    if (!g_exact || drift > DRIFT_MS || drift < -DRIFT_MS) g_offsetMs = board - up;
    g_checkTick = pit::ticks();
    g_synced = true;
}
}

int daysInMonth(int y, int m) {
    static const int d[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m < 1 || m > 12) return 30;
    return (m == 2 && leap(y)) ? 29 : d[m - 1];
}

int weekdayOf(int y, int m, int d) { return dayOfWeek(y, m, d); }

yvak::u64 toEpoch(const DateTime& t) {
    yvak::u64 days = 0;
    for (int y = 2000; y < t.year; ++y) days += leap(y) ? 366 : 365;
    for (int m = 1; m < t.month; ++m) days += (yvak::u64)daysInMonth(t.year, m);
    days += (yvak::u64)(t.day - 1);
    return days * 86400ull + (yvak::u64)t.hour * 3600 + (yvak::u64)t.minute * 60 + (yvak::u64)t.second;
}

DateTime fromEpoch(yvak::u64 s) {
    DateTime t;
    yvak::u64 days = s / 86400, rem = s % 86400;
    t.hour = (int)(rem / 3600); t.minute = (int)(rem % 3600 / 60); t.second = (int)(rem % 60);
    int y = 2000;
    for (;;) { int n = leap(y) ? 366 : 365; if (days < (yvak::u64)n) break; days -= (yvak::u64)n; ++y; }
    int m = 1;
    for (;;) { int n = daysInMonth(y, m); if (days < (yvak::u64)n) break; days -= (yvak::u64)n; ++m; }
    t.year = y; t.month = m; t.day = (int)days + 1;
    t.weekday = dayOfWeek(t.year, t.month, t.day);
    return t;
}

yvak::u64 utcMs() {
    // Порты часов читают по двум адресам подряд: два ядра сразу перепутали бы регистры.
    if (!g_synced || pit::ticks() - g_checkTick > hz() * CHECK_S) { Guard guard(g_clockLock); resync(); }
    yvak::i64 v = g_offsetMs + upMs();
    return v < 0 ? 0 : (yvak::u64)v;
}
yvak::u64 epoch() { return utcMs() / 1000; }

void correct(yvak::u64 trueUtcMs) {
    Guard guard(g_clockLock);
    yvak::i64 was = g_synced ? g_offsetMs + upMs() : (yvak::i64)trueUtcMs;
    g_boardFixMs = (yvak::i64)trueUtcMs - (yvak::i64)toEpoch(now()) * 1000;
    g_offsetMs = (yvak::i64)trueUtcMs - upMs();
    g_shiftMs = g_shiftMs + ((yvak::i64)trueUtcMs - was);
    g_exact = true;
    g_checkTick = pit::ticks();
    g_synced = true;
}
yvak::i64 shiftMs() { return g_shiftMs; }

void setTzOffset(int minutes) { g_tz = minutes; }
int tzOffset() { return g_tz; }

DateTime localFromEpoch(yvak::u64 s) {
    yvak::i64 v = (yvak::i64)s + (yvak::i64)g_tz * 60;
    if (v < 0) v = 0;
    return fromEpoch((yvak::u64)v);
}

DateTime local() { return localFromEpoch(epoch()); }

void setLocal(const DateTime& lt) {
    yvak::i64 was = (yvak::i64)utcMs();
    Guard guard(g_clockLock);
    yvak::i64 v = (yvak::i64)toEpoch(lt) - (yvak::i64)g_tz * 60;
    if (v < 0) v = 0;
    DateTime t = fromEpoch((yvak::u64)v);
    u8 regB = readReg(0x0B);
    bool binary = regB & 0x04;
    auto enc = [&](int x) -> u8 { return binary ? (u8)x : bin2bcd(x); };
    writeReg(0x0B, (u8)(regB | 0x80));
    writeReg(0x00, enc(t.second));
    writeReg(0x02, enc(t.minute));
    writeReg(0x04, enc(t.hour));
    writeReg(0x07, enc(t.day));
    writeReg(0x08, enc(t.month));
    writeReg(0x09, enc(t.year % 100));
    writeReg(0x0B, regB);
    g_boardFixMs = 0;
    g_exact = false;
    resync();
    g_shiftMs = g_shiftMs + (g_offsetMs + upMs() - was);
}
}
