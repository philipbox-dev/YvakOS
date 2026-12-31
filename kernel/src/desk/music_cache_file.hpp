// ЫвакОС - кеш медиатеки: запись о треке и её вид в файле. Чистый разбор байтов, проверка
// tests/test_music_cache.cpp.
//
// Файл: "YMC1", число записей, CRC32 тела, тело. В записи числа и строки с длиной впереди.
#pragma once
#include "../types.h"
#include "../lib/string.h"

namespace yvak::desk::musiccache {
struct Entry {
    char path[256];
    u64 size;
    u32 mtime, ms;
    u16 no, year;
    bool bad;                                    // не звук или испорчен: второй раз не открываем
    char title[112], artist[80], album[80];
};
constexpr u32 HEAD = 12, NUMBERS = 21;
constexpr u32 MAX_ENTRY = NUMBERS + 4 + 256 + 112 + 80 + 80;

struct Writer {
    u8* p; u32 cap, n = 0;
    bool ok = true;
    void num(u64 v, int bytes) { for (int i = 0; i < bytes; ++i) { if (n >= cap) { ok = false; return; } p[n++] = (u8)(v >> (8 * i)); } }
    void str(const char* s) { const u32 len = (u32)strlen(s); num(len, 1); for (u32 i = 0; i < len; ++i) num((u8)s[i], 1); }
    void entry(const Entry& e) {
        num(e.size, 8); num(e.mtime, 4); num(e.ms, 4); num(e.no, 2); num(e.year, 2); num(e.bad, 1);
        str(e.path); str(e.title); str(e.artist); str(e.album);
    }
};

struct Reader {
    const u8* p; u32 len, n = 0;
    bool ok = true;
    u64 num(int bytes) {
        if (!ok || len - n < (u32)bytes) { ok = false; return 0; }
        u64 v = 0;
        for (int i = 0; i < bytes; ++i) v |= (u64)p[n++] << (8 * i);
        return v;
    }
    void str(char* d, u32 cap) {
        const u32 k = (u32)num(1);
        d[0] = 0;
        if (!ok || k >= cap || len - n < k) { ok = false; return; }
        memcpy(d, p + n, k); d[k] = 0; n += k;
    }
    bool entry(Entry& e) {
        memset(&e, 0, sizeof(e));
        e.size = num(8); e.mtime = (u32)num(4); e.ms = (u32)num(4); e.no = (u16)num(2); e.year = (u16)num(2); e.bad = num(1);
        str(e.path, sizeof(e.path)); str(e.title, sizeof(e.title)); str(e.artist, sizeof(e.artist)); str(e.album, sizeof(e.album));
        return ok;
    }
};
}
