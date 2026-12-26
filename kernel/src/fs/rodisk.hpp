// ЫвакОС - чтение раздела по байтам для файловых систем "только чтение".
//
// Служебные структуры (inode, каталоги, таблицы) лежат мелко и читаются по кругу, поэтому
// они идут через кэш страниц по 4 КиБ. Данные файлов идут мимо него, сразу в буфер.
#pragma once
#include "../types.h"
#include "../drivers/blk.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"

namespace yvak::vol {
inline u16 le16(const u8* p) { return (u16)(p[0] | (p[1] << 8)); }
inline u32 le32(const u8* p) { return p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
inline u64 le64(const u8* p) { return le32(p) | ((u64)le32(p + 4) << 32); }
inline u16 be16(const u8* p) { return (u16)((p[0] << 8) | p[1]); }
inline u32 be32(const u8* p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
inline u64 be64(const u8* p) { return ((u64)be32(p) << 32) | be32(p + 4); }

// Буфер из кучи, который освобождается сам.
struct Buf {
    u8* p = nullptr;
    u64 n = 0;
    Buf() {}
    explicit Buf(u64 size) { p = static_cast<u8*>(heap::kmalloc(size ? size : 1)); n = p ? size : 0; }
    ~Buf() { if (p) heap::kfree(p); }
    Buf(const Buf&) = delete;
    Buf& operator=(const Buf&) = delete;
    explicit operator bool() const { return p != nullptr; }
    u8* release() { u8* r = p; p = nullptr; n = 0; return r; }
};

class RoDisk {
public:
    int dev = -1;
    u64 first = 0, count = 0;

    ~RoDisk() { if (mem_) heap::kfree(mem_); }

    u64 bytesTotal() const { return count * 512; }

    // Любое смещение и длина. Чтение за концом раздела - ошибка.
    bool read(u64 off, void* out, u64 len) {
        u8* d = static_cast<u8*>(out);
        if (off > bytesTotal() || len > bytesTotal() - off) return false;
        while (len) {
            u64 in = off % LINE;
            if (!in && len >= LINE * 2) {
                u64 n = len / 512;
                if (n > DIRECT) n = DIRECT;
                if (!blk::readDev(dev, first + off / 512, d, (u32)n)) return false;
                off += n * 512; d += n * 512; len -= n * 512;
                continue;
            }
            const u8* l = line(off / LINE);
            if (!l) return false;
            u64 n = LINE - in < len ? LINE - in : len;
            memcpy(d, l + in, n);
            off += n; d += n; len -= n;
        }
        return true;
    }

private:
    static constexpr u64 LINE = 4096, DIRECT = 1024;
    static constexpr int LINES = 128;
    u8* mem_ = nullptr;
    u64 tag_[LINES];
    u64 used_[LINES];
    u64 tick_ = 0;

    const u8* line(u64 idx) {
        if (!mem_) {
            mem_ = static_cast<u8*>(heap::kmalloc(LINE * LINES));
            if (!mem_) return nullptr;
            for (int i = 0; i < LINES; ++i) { tag_[i] = ~0ull; used_[i] = 0; }
        }
        int old = 0;
        for (int i = 0; i < LINES; ++i) {
            if (tag_[i] == idx) { used_[i] = ++tick_; return mem_ + (u64)i * LINE; }
            if (used_[i] < used_[old]) old = i;
        }
        u64 sec = idx * (LINE / 512), n = LINE / 512;
        if (sec >= count) return nullptr;
        u8* m = mem_ + (u64)old * LINE;
        tag_[old] = ~0ull;
        if (n > count - sec) { n = count - sec; memset(m, 0, LINE); }
        if (!blk::readDev(dev, first + sec, m, (u32)n)) return nullptr;
        tag_[old] = idx; used_[old] = ++tick_;
        return m;
    }
};

// Имя с диска в UTF-8. Возвращает длину без нуля; лишнее отрезается по целому символу.
inline int utf16ToUtf8(const u8* s, int units, bool big, char* out, int cap) {
    int k = 0;
    for (int i = 0; i < units; ++i) {
        u32 c = big ? be16(s + i * 2) : le16(s + i * 2);
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < units) {
            u32 lo = big ? be16(s + i * 2 + 2) : le16(s + i * 2 + 2);
            if (lo >= 0xDC00 && lo < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00); ++i; }
        }
        int n = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
        if (k + n >= cap) break;
        if (n == 1) out[k] = (char)c;
        else if (n == 2) { out[k] = (char)(0xC0 | (c >> 6)); out[k + 1] = (char)(0x80 | (c & 63)); }
        else if (n == 3) { out[k] = (char)(0xE0 | (c >> 12)); out[k + 1] = (char)(0x80 | ((c >> 6) & 63)); out[k + 2] = (char)(0x80 | (c & 63)); }
        else { out[k] = (char)(0xF0 | (c >> 18)); out[k + 1] = (char)(0x80 | ((c >> 12) & 63)); out[k + 2] = (char)(0x80 | ((c >> 6) & 63)); out[k + 3] = (char)(0x80 | (c & 63)); }
        k += n;
    }
    out[k] = 0;
    return k;
}

inline void copyName(char* d, const u8* s, int n, int cap) {
    if (n > cap - 1) { n = cap - 1; while (n > 0 && (s[n] & 0xC0) == 0x80) --n; }
    memcpy(d, s, (u64)n);
    d[n] = 0;
}
}
