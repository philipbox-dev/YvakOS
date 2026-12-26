// ЫвакОС - Табло: разбор ~/Табло.txt и расчёт строк. Без рисования и без ядра,
// поэтому проверяется тестом на хосте (test_tablo).
//
//   # Расписание            заголовок
//   09:00 | Физика | каб. 4         время, что, где, статус (необязательно)
//   пн-пт 08:30 | Линейка | двор    только в эти дни
//   Любая другая строка             бегущая строка внизу
#pragma once
#include "../types.h"

namespace yvak::desk::tablo {
constexpr int MAX_ROWS = 96, DAY_MIN = 24 * 60, SOON_MIN = 60;
constexpr u8 EVERY_DAY = 0x7F;

// Кусок исходного текста, без копирования.
struct Span { const char* s = nullptr; int n = 0; };
struct Row { int minute = 0; u8 days = EVERY_DAY; Span what, where, status; };

struct Board {
    Span title;
    Row rows[MAX_ROWS];
    int n = 0;
    Span news[16];
    int nnews = 0;
};

enum Phase : u8 { PH_LATER, PH_SOON, PH_NOW, PH_TOMORROW };
struct Shown { const Row* row; Phase phase; int left; };   // left - минут до начала

inline Span trim(const char* a, const char* b) {
    while (a < b && (*a == ' ' || *a == '\t' || *a == '\r')) ++a;
    while (b > a && (b[-1] == ' ' || b[-1] == '\t' || b[-1] == '\r')) --b;
    return { a, (int)(b - a) };
}

// Буква кириллицы или латиницы заглавной: на перекидном табло строчных не бывает.
inline u32 upper(u32 c) {
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c >= 0x430 && c <= 0x44F) return c - 32;
    if (c >= 0x450 && c <= 0x45F) return c - 80;
    return c;
}

inline u32 nextCp(const char*& s, const char* e) {
    u8 c = (u8)*s++;
    int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    u32 v = more == 3 ? c & 7 : more == 2 ? c & 15 : more == 1 ? c & 31 : c;
    while (more-- && s < e && ((u8)*s & 0xC0) == 0x80) v = (v << 6) | ((u8)*s++ & 63);
    return v;
}

// Строку в ячейки: лишнее обрезается, пустое место - пробелы.
inline void toCells(Span t, u32* out, int cells) {
    const char* p = t.s;
    const char* e = t.s + t.n;
    for (int i = 0; i < cells; ++i) out[i] = p < e ? upper(nextCp(p, e)) : ' ';
}

inline int parseTime(const char* s, const char* e) {
    int h = 0, m = 0, d = 0;
    while (s < e && *s >= '0' && *s <= '9' && d < 2) { h = h * 10 + (*s++ - '0'); ++d; }
    if (!d || s >= e || (*s != ':' && *s != '.')) return -1;
    ++s;
    if (e - s != 2 || s[0] < '0' || s[0] > '5' || s[1] < '0' || s[1] > '9') return -1;
    m = (s[0] - '0') * 10 + (s[1] - '0');
    return h > 23 ? -1 : h * 60 + m;
}

inline int dayAt(const char* s, const char* e) {
    static const u32 NAMES[7][2] = { { 0x41F, 0x41D }, { 0x412, 0x422 }, { 0x421, 0x420 }, { 0x427, 0x422 },
                                     { 0x41F, 0x422 }, { 0x421, 0x411 }, { 0x412, 0x421 } };
    if (e - s < 4) return -1;
    u32 a = upper(nextCp(s, e)), b = upper(nextCp(s, e));
    for (int i = 0; i < 7; ++i) if (NAMES[i][0] == a && NAMES[i][1] == b) return i;
    return -1;
}

// "пн", "пн,ср,пт", "пн-пт", "сб-вт". 0 - это не дни.
inline u8 parseDays(const char* s, const char* e) {
    u8 mask = 0;
    while (s < e) {
        int from = dayAt(s, e), to;
        if (from < 0) return 0;
        s += 4;
        to = from;
        if (s < e && *s == '-') { to = dayAt(s + 1, e); if (to < 0) return 0; s += 5; }
        for (int d = from;; d = (d + 1) % 7) { mask |= (u8)(1 << d); if (d == to) break; }
        if (s < e) { if (*s != ',') return 0; ++s; }
    }
    return mask;
}

inline bool parseRow(Span line, Row& r) {
    const char* e = line.s + line.n;
    const char* bar = line.s;
    while (bar < e && *bar != '|') ++bar;
    if (bar == e) return false;
    Span head = trim(line.s, bar);
    const char* he = head.s + head.n;
    const char* sp = he;
    while (sp > head.s && sp[-1] != ' ') --sp;
    r = Row();
    r.minute = parseTime(sp, he);
    if (r.minute < 0) return false;
    Span days = trim(head.s, sp);
    if (days.n && !(r.days = parseDays(days.s, days.s + days.n))) return false;
    Span* col[] = { &r.what, &r.where, &r.status };
    for (Span* c : col) {
        if (bar >= e) break;
        const char* from = ++bar;
        while (bar < e && *bar != '|') ++bar;
        *c = trim(from, bar);
    }
    return true;
}

inline void parse(const char* text, int len, Board& b) {
    b = Board();
    const char* e = text + len;
    if (len >= 3 && (u8)text[0] == 0xEF && (u8)text[1] == 0xBB && (u8)text[2] == 0xBF) text += 3;
    while (text < e) {
        const char* nl = text;
        while (nl < e && *nl != '\n') ++nl;
        Span l = trim(text, nl);
        text = nl + 1;
        if (!l.n) continue;
        if (l.s[0] == '#') { if (!b.title.n) b.title = trim(l.s + 1, l.s + l.n); continue; }
        Row r;
        if (parseRow(l, r)) { if (b.n < MAX_ROWS) b.rows[b.n++] = r; }
        else if (b.nnews < 16) b.news[b.nnews++] = l;
    }
    for (int i = 1; i < b.n; ++i) {
        Row x = b.rows[i];
        int j = i - 1;
        for (; j >= 0 && b.rows[j].minute > x.minute; --j) b.rows[j + 1] = b.rows[j];
        b.rows[j + 1] = x;
    }
}

// Что показать в минуту now дня day (0 - понедельник): идущее сейчас, дальше по порядку,
// а если место осталось, то и завтрашнее. Идёт последнее из начавшихся, но не дольше двух
// часов, если после него сегодня ничего нет.
inline int visible(const Board& b, int day, int now, Shown* out, int cap) {
    constexpr int LAST_LASTS = 120;
    int n = 0, current = -1;
    bool more = false;
    for (int i = 0; i < b.n; ++i) {
        if (!(b.rows[i].days >> day & 1)) continue;
        if (b.rows[i].minute <= now) current = i; else more = true;
    }
    if (current >= 0 && !more && now - b.rows[current].minute >= LAST_LASTS) current = -1;
    for (int i = 0; i < b.n && n < cap; ++i) {
        const Row& r = b.rows[i];
        if (!(r.days >> day & 1)) continue;
        bool same = current >= 0 && r.minute == b.rows[current].minute;
        if (r.minute <= now && !same) continue;
        int left = r.minute - now;
        out[n++] = { &r, same ? PH_NOW : left <= SOON_MIN ? PH_SOON : PH_LATER, same ? 0 : left };
    }
    int next = (day + 1) % 7;
    for (int i = 0; i < b.n && n < cap; ++i)
        if (b.rows[i].days >> next & 1) out[n++] = { &b.rows[i], PH_TOMORROW, b.rows[i].minute + DAY_MIN - now };
    return n;
}
}
