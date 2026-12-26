// ЫвакОС - чтение архивов zip (docx, odt, epub и обычные архивы). Читает и zip64, лишь бы
// размеры влезали в память. Без зависимостей от ядра: проверяет tests/test_unzip.
#pragma once
#include "../types.h"
#include "../ui/inflate.hpp"
#include "../ui/deflate.hpp"

namespace yvak::unzip {
inline u16 le16(const u8* p) { return (u16)(p[0] | p[1] << 8); }
inline u32 le32(const u8* p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
inline u64 le64(const u8* p) { return le32(p) | (u64)le32(p + 4) << 32; }

struct Entry {
    char name[256];
    bool dir, encrypted, utf8;
    u16 method, dosTime, dosDate;
    u32 crc;
    u64 packed, size, offset;       // offset - заголовок файла внутри архива
};

class Archive {
public:
    bool open(const u8* d, u64 n) {
        d_ = d; n_ = n; pos_ = 0; left_ = 0;
        if (n < 22) return false;
        u64 low = n > 22 + 65535 ? n - 22 - 65535 : 0;
        for (u64 i = n - 22;; --i) {
            if (le32(d + i) == 0x06054b50) return readEnd(i);
            if (i == low) return false;
        }
    }
    u64 count() const { return total_; }

    void rewind() { pos_ = start_; left_ = total_; }
    bool next(Entry& e) {
        if (!left_ || pos_ > n_ || n_ - pos_ < 46 || le32(d_ + pos_) != 0x02014b50) return false;
        const u8* h = d_ + pos_;
        u32 nl = le16(h + 28), xl = le16(h + 30), cl = le16(h + 32);
        if (n_ - pos_ - 46 < (u64)nl + xl + cl) return false;
        u16 flags = le16(h + 8);
        e.encrypted = flags & 1; e.utf8 = flags & (1 << 11);
        e.method = le16(h + 10); e.dosTime = le16(h + 12); e.dosDate = le16(h + 14);
        e.crc = le32(h + 16); e.packed = le32(h + 20); e.size = le32(h + 24); e.offset = le32(h + 42);
        u32 k = nl < 255 ? nl : 255;
        // Обрезая длинное имя, не рвём букву пополам.
        while (k && k < nl && (h[46 + k] & 0xC0) == 0x80) --k;
        for (u32 i = 0; i < k; ++i) e.name[i] = h[46 + i] == '\\' ? '/' : (char)h[46 + i];
        e.name[k] = 0;
        e.dir = k && e.name[k - 1] == '/';
        zip64(h + 46 + nl, xl, e);
        pos_ += 46 + (u64)nl + xl + cl;
        --left_;
        return true;
    }
    bool find(const char* name, Entry& e) {
        rewind();
        while (next(e)) {
            u32 i = 0;
            while (name[i] && name[i] == e.name[i]) ++i;
            if (!name[i] && !e.name[i]) return true;
        }
        return false;
    }
    // out вмещает e.size байт. false - испорчено, зашифровано или незнакомое сжатие.
    bool extract(const Entry& e, u8* out) const {
        if (e.encrypted || e.offset > n_ || n_ - e.offset < 30) return false;
        const u8* h = d_ + e.offset;
        if (le32(h) != 0x04034b50) return false;
        u64 at = e.offset + 30 + le16(h + 26) + le16(h + 28);
        if (at > n_ || n_ - at < e.packed) return false;
        u64 got = 0;
        if (e.method == 0) {
            if (e.packed != e.size) return false;
            for (u64 i = 0; i < e.size; ++i) out[i] = d_[at + i];
            got = e.size;
        } else if (e.method == 8) {
            if (!inflate::run(d_ + at, e.packed, out, e.size, got)) return false;
        } else return false;
        return got == e.size && deflate::crc32(out, got) == e.crc;
    }

private:
    const u8* d_ = nullptr;
    u64 n_ = 0, start_ = 0, total_ = 0, pos_ = 0, left_ = 0;

    bool readEnd(u64 i) {
        total_ = le16(d_ + i + 10);
        u64 size = le32(d_ + i + 12);
        start_ = le32(d_ + i + 16);
        if (i >= 20 && le32(d_ + i - 20) == 0x07064b50) {
            u64 at = le64(d_ + i - 12);
            if (at < n_ && n_ - at >= 56 && le32(d_ + at) == 0x06064b50) {
                total_ = le64(d_ + at + 32); size = le64(d_ + at + 40); start_ = le64(d_ + at + 48);
            }
        }
        if (start_ > n_ || size > n_ - start_) return false;
        rewind();
        return true;
    }
    static void zip64(const u8* x, u32 n, Entry& e) {
        u32 i = 0;
        while (n - i >= 4) {
            u32 id = le16(x + i), len = le16(x + i + 2);
            i += 4;
            if (len > n - i) return;
            if (id == 1) {
                const u8* p = x + i; const u8* end = p + len;
                auto take = [&](u64& v) { if (v == 0xFFFFFFFFu && end - p >= 8) { v = le64(p); p += 8; } };
                take(e.size); take(e.packed); take(e.offset);
                return;
            }
            i += len;
        }
    }
};
}
