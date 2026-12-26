// ЫвакОС - запись архивов zip. Каждый файл сжимается deflate, а если сжатый не меньше,
// кладётся как есть. Имена в UTF-8 (флаг 11), папки отдельными записями с "/" на конце.
// Весь архив собирается в памяти: zipBound() говорит, сколько её дать с запасом.
#pragma once
#include "deflate.hpp"

namespace yvak::zip {
struct Entry {
    const char* name;     // путь внутри архива через "/", без "/" в начале
    const u8* data;
    u64 len;
    bool dir;
    u16 dosTime, dosDate; // время изменения в формате MS-DOS, 0 - 1980-01-01
};

inline u64 nameLen(const char* s) { u64 n = 0; while (s[n]) ++n; return n; }

// Сколько памяти хватит наверняка: данные как есть плюс заголовки.
inline u64 bound(const Entry* e, int n) {
    u64 b = 22;
    for (int i = 0; i < n; ++i) b += 30 + 46 + 2 * (nameLen(e[i].name) + 1) + e[i].len + e[i].len / 8 + 64;
    return b;
}

inline void le16(u8* p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
inline void le32(u8* p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }

// Архив в out (размер cap не меньше bound). scratch: deflate::HASH_N чисел i32.
// Возвращает длину архива или 0, если что-то не влезло (файлы больше 4 ГБ zip64 не делаем).
inline u64 build(const Entry* e, int n, u8* out, u64 cap, i32* scratch) {
    u64 pos = 0;
    constexpr int MAX = 4096;
    if (n > MAX) return 0;
    static u32 offs[MAX], crcs[MAX], csz[MAX];
    static u16 meth[MAX];
    for (int i = 0; i < n; ++i) {
        const Entry& f = e[i];
        u64 nl = nameLen(f.name) + (f.dir ? 1 : 0);
        if (f.len >= 0xFFFFFFFFull || pos + 30 + nl > cap) return 0;
        offs[i] = (u32)pos;
        u8* h = out + pos;
        u8* body = h + 30 + nl;
        u64 room = cap - (pos + 30 + nl);
        u32 crc = f.dir ? 0 : deflate::crc32(f.data, f.len);
        u64 clen = 0;
        u16 m = 0;
        if (!f.dir && f.len > 0) {
            u64 z = deflate::encode(f.data, f.len, body, room < f.len ? room : f.len, scratch);
            if (z && z < f.len) { clen = z; m = 8; }
            else {
                if (f.len > room) return 0;
                for (u64 k = 0; k < f.len; ++k) body[k] = f.data[k];
                clen = f.len;
            }
        }
        le32(h, 0x04034b50); le16(h + 4, 20); le16(h + 6, 1 << 11); le16(h + 8, m);
        le16(h + 10, f.dosTime); le16(h + 12, f.dosDate);
        le32(h + 14, crc); le32(h + 18, (u32)clen); le32(h + 22, (u32)f.len);
        le16(h + 26, (u32)nl); le16(h + 28, 0);
        for (u64 k = 0; k < nl; ++k) h[30 + k] = k < nl - (f.dir ? 1 : 0) ? (u8)f.name[k] : '/';
        crcs[i] = crc; csz[i] = (u32)clen; meth[i] = m;
        pos += 30 + nl + clen;
    }
    u64 cdStart = pos;
    for (int i = 0; i < n; ++i) {
        const Entry& f = e[i];
        u64 nl = nameLen(f.name) + (f.dir ? 1 : 0);
        if (pos + 46 + nl > cap) return 0;
        u8* c = out + pos;
        le32(c, 0x02014b50); le16(c + 4, 0x031E); le16(c + 6, 20); le16(c + 8, 1 << 11); le16(c + 10, meth[i]);
        le16(c + 12, f.dosTime); le16(c + 14, f.dosDate);
        le32(c + 16, crcs[i]); le32(c + 20, csz[i]); le32(c + 24, (u32)f.len);
        le16(c + 28, (u32)nl); le16(c + 30, 0); le16(c + 32, 0); le16(c + 34, 0); le16(c + 36, 0);
        // Права как у файлов Unix: папка 040755, файл 0100644.
        le32(c + 38, (f.dir ? 0040755u : 0100644u) << 16 | (f.dir ? 0x10 : 0));
        le32(c + 42, offs[i]);
        for (u64 k = 0; k < nl; ++k) c[46 + k] = k < nl - (f.dir ? 1 : 0) ? (u8)f.name[k] : '/';
        pos += 46 + nl;
    }
    if (pos + 22 > cap) return 0;
    u8* z = out + pos;
    le32(z, 0x06054b50); le16(z + 4, 0); le16(z + 6, 0); le16(z + 8, (u32)n); le16(z + 10, (u32)n);
    le32(z + 12, (u32)(pos - cdStart)); le32(z + 16, (u32)cdStart); le16(z + 20, 0);
    return pos + 22;
}
}
