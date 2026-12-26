// ЫвакОС - чтение tar (ustar, длинные имена GNU и pax) и снятие сжатия gzip и zstd.
// Общее для команды tar и "Распаковать" в Файлах.
#pragma once
#include "string.h"
#include "unzip.hpp"
#include "zstd.hpp"
#include "new.hpp"
#include "../mem/heap.hpp"

namespace yvak::untar {
struct Item {
    char name[600];             // без "./" и "/" в начале
    char link[101];
    char type;                  // '0' файл, '5' папка, '2' ссылка
    u32  mode;
    u64  size, mtime;
    const char* body;
    bool isDir() const { return type == '5'; }
    bool isFile() const { return type == '0' || type == 0 || type == '7'; }
};

inline u64 octal(const u8* p, int n) {
    u64 v = 0;
    if (p[0] & 0x80) { for (int i = n > 9 ? n - 8 : 1; i < n; ++i) v = v << 8 | p[i]; return v; }     // большие числа GNU tar
    for (int i = 0; i < n && p[i]; ++i) if (p[i] >= '0' && p[i] <= '7') v = v * 8 + (u64)(p[i] - '0');
    return v;
}

class Reader {
public:
    const char* error = nullptr;
    Reader(const char* d, u64 n) : d_(d), n_(n) {}
    static bool looks(const char* d, u64 n) { return n >= 512 && d[0] && sumOk(reinterpret_cast<const u8*>(d)); }

    bool next(Item& e) {
        long_[0] = 0;
        while (at_ + 512 <= n_) {
            const u8* h = reinterpret_cast<const u8*>(d_) + at_;
            if (!h[0]) return false;
            if (!sumOk(h)) { error = "архив испорчен"; return false; }
            e.size = octal(h + 124, 12); e.type = (char)h[156]; e.body = d_ + at_ + 512;
            if (e.size > n_ - at_ - 512) { error = "архив оборван"; return false; }
            at_ += 512 + (e.size + 511) / 512 * 512;
            if (e.type == 'L') { keepLong(e.body, e.size); continue; }
            if (e.type == 'x') { pax(e.body, e.size); continue; }
            if (e.type == 'g') continue;
            e.mode = (u32)octal(h + 100, 8); e.mtime = octal(h + 136, 12);
            memcpy(e.link, h + 157, 100); e.link[100] = 0;
            name(h, e.name);
            if (!e.name[0]) { long_[0] = 0; continue; }
            return true;
        }
        return false;
    }

private:
    const char* d_; u64 n_, at_ = 0; char long_[512];

    static bool sumOk(const u8* h) { u32 s = 0; for (int i = 0; i < 512; ++i) s += i >= 148 && i < 156 ? 32 : h[i]; return s == octal(h + 148, 8); }
    void keepLong(const char* s, u64 n) { if (n > 511) n = 511; memcpy(long_, s, n); long_[n] = 0; }
    void pax(const char* s, u64 n) {                    // записи "длина path=имя\n"
        for (u64 i = 0; i < n;) {
            u64 len = 0, from = i;
            while (i < n && s[i] >= '0' && s[i] <= '9' && len < n) len = len * 10 + (u64)(s[i++] - '0');
            if (!len || len > n - from) break;
            if (i + 6 < n && !memcmp(s + i, " path=", 6) && len > i - from + 7) keepLong(s + i + 6, len - (i - from) - 7);
            i = from + len;
        }
    }
    void name(const u8* h, char* out) const {
        char t[600]; int k = 0;
        auto add = [&](const u8* s, int cap) { for (int i = 0; i < cap && s[i]; ++i) t[k++] = (char)s[i]; };
        if (long_[0]) for (; long_[k]; ++k) t[k] = long_[k];
        else { if (!memcmp(h + 257, "ustar", 5) && h[345]) { add(h + 345, 155); t[k++] = '/'; } add(h, 100); }
        t[k] = 0;
        const char* s = t;
        while (s[0] == '.' && s[1] == '/') s += 2;
        while (*s == '/') ++s;
        int i = 0; for (; s[i]; ++i) out[i] = s[i];
        out[i] = 0;
    }
};

inline bool isGzip(const u8* d, u64 n) { return n > 2 && d[0] == 0x1F && d[1] == 0x8B; }
inline bool isZstd(const u8* d, u64 n) { return n > 4 && unzip::le32(d) == 0xFD2FB528u; }
constexpr u64 MAX_PLAIN = 512ull << 20;

// room(сколько) -> буфер или nullptr. Возвращает ошибку или nullptr, если всё вышло.
template <typename F> const char* gunzip(const u8* d, u64 n, F&& room, u64& got) {
    got = 0;
    if (n < 18 || !isGzip(d, n) || d[2] != 8) return "это не gzip";
    u64 p = 10; u8 fl = d[3];
    if (fl & 4) p += 2 + (u64)unzip::le16(d + 10);
    if (fl & 8) { while (p < n && d[p]) ++p; ++p; }
    if (fl & 16) { while (p < n && d[p]) ++p; ++p; }
    if (fl & 2) p += 2;
    if (p + 8 > n) return "файл оборван";
    u32 size = unzip::le32(d + n - 4); u8* out = size > MAX_PLAIN ? nullptr : room(size);
    if (!out) return "не хватает памяти";
    if (!inflate::run(d + p, n - p, out, size, got) || got != size) return "архив испорчен";
    return deflate::crc32(out, got) == unzip::le32(d + n - 8) ? nullptr : "не сошлась контрольная сумма";
}

template <typename F> const char* unzstd(const u8* d, u64 n, F&& room, u64& got) {
    got = 0;
    if (n < 6 || !isZstd(d, n)) return "это не zstd";
    zstd::Decoder* z = static_cast<zstd::Decoder*>(heap::kmalloc(sizeof(zstd::Decoder)));
    if (!z) return "не хватает памяти";
    // Размер в заголовке бывает не записан: тогда пробуем всё больший буфер.
    u64 cap = zstd::Decoder::contentSize(d, n); bool known = cap != 0, ok = false;
    if (!known) cap = n * 8 + 65536;
    for (; cap <= MAX_PLAIN && !ok; cap *= 4) {
        u8* out = room(cap);
        if (!out) break;
        new (z) zstd::Decoder();
        ok = z->run(d, n, out, cap, got);
        if (known) break;
    }
    heap::kfree(z);
    return ok ? nullptr : "не распаковалось";
}
}
