// ЫвакОС - постоянный журнал: чистая часть без ФС и потоков, её проверяет тест.
// Файлы лежат в /home/.journal и называются "0042_2026-11-30_12-51_001.log": номер
// загрузки идёт первым, поэтому порядок верный, даже если часы платы сбиты. Загрузка
// пишется кусками: дописать в конец файла на exFAT можно только переписав файл целиком,
// и маленький кусок переписывать дёшево.
#pragma once
#include "../types.h"

namespace yvak::journal {
constexpr int KEEP_BOOTS = 20;
constexpr yvak::u32 PART_BYTES = 256 * 1024;
constexpr int MAX_PARTS = 128;            // 32 МБ на загрузку

// Какой кусок кольца журнала ядра ещё не записан. Кольцо хранит байты
// [total - len, total), запись дошла до from. lost - сколько успело вытесниться.
struct RingSpan {
    yvak::u32 offset = 0, count = 0;
    yvak::u64 lost = 0;
};

inline RingSpan ringSince(yvak::u64 total, yvak::u32 len, yvak::u64 from, yvak::u32 cap) {
    RingSpan r;
    yvak::u64 first = total - len;
    if (from < first) { r.lost = first - from; from = first; }
    if (from > total) from = total;
    yvak::u64 avail = total - from;
    r.offset = (yvak::u32)(from - first);
    r.count = (yvak::u32)(avail < cap ? avail : cap);
    return r;
}

// Номер загрузки из имени файла журнала, -1 если имя не наше.
inline int bootNumber(const char* name) {
    int v = 0, digits = 0;
    for (; name[digits] >= '0' && name[digits] <= '9'; ++digits) {
        if (digits >= 6) return -1;
        v = v * 10 + (name[digits] - '0');
    }
    if (!digits || name[digits] != '_') return -1;
    int n = 0;
    while (name[n]) ++n;
    if (n < 4 || name[n - 4] != '.' || name[n - 3] != 'l' || name[n - 2] != 'o' || name[n - 1] != 'g') return -1;
    return v;
}

// Удалять ли файл с номером number, когда новая загрузка получила номер newest.
inline bool shouldPrune(int number, int newest) { return number >= 0 && number <= newest - KEEP_BOOTS; }

inline void makeName(char* out, int cap, int number, int year, int month, int day, int hour, int minute, int part) {
    char t[48];
    int k = 0;
    auto put = [&](int v, int width) {
        char d[12];
        int n = 0;
        do { d[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 11);
        for (int i = n; i < width; ++i) t[k++] = '0';
        while (n) t[k++] = d[--n];
    };
    put(number < 0 ? 0 : number, 4);
    t[k++] = '_';
    put(year, 4); t[k++] = '-'; put(month, 2); t[k++] = '-'; put(day, 2);
    t[k++] = '_';
    put(hour, 2); t[k++] = '-'; put(minute, 2);
    t[k++] = '_';
    put(part < 0 ? 0 : part, 3);
    const char* ext = ".log";
    while (*ext) t[k++] = *ext++;
    t[k] = 0;
    int i = 0;
    for (; t[i] && i < cap - 1; ++i) out[i] = t[i];
    if (cap > 0) out[i] = 0;
}

// Где резать полный кусок: после последнего перевода строки во второй половине, чтобы
// строка не рвалась между файлами. Нет такого - режем ровно по len.
inline yvak::u32 cutAt(const char* buf, yvak::u32 len) {
    for (yvak::u32 i = len; i > len / 2; --i)
        if (buf[i - 1] == '\n') return i;
    return len;
}
}
