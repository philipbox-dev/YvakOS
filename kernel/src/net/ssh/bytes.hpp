// ЫвакОС - SSH: буфер, который растёт, и чтение полей пакета (RFC 4251, раздел 5).
// Вся папка net/ssh без зависимостей от ядра: сеть, случайные числа и память дают снаружи.
#pragma once
#include "../../types.h"

namespace yvak::net::ssh {
void* memAlloc(u64 n);
void  memFree(void* p);
void  randomBytes(void* out, int n);

inline void wipe(void* p, u64 n) { volatile u8* b = static_cast<volatile u8*>(p); while (n--) *b++ = 0; }
inline void copy(void* d, const void* s, u64 n) { if (n) __builtin_memmove(d, s, n); }
inline u64  len(const char* s) { u64 n = 0; while (s[n]) ++n; return n; }
inline bool same(const void* a, const void* b, u64 n) {
    const u8 *x = static_cast<const u8*>(a), *y = static_cast<const u8*>(b);
    u8 d = 0;
    for (u64 i = 0; i < n; ++i) d |= (u8)(x[i] ^ y[i]);
    return !d;
}
inline void be32(u8* d, u32 v) { d[0] = (u8)(v >> 24); d[1] = (u8)(v >> 16); d[2] = (u8)(v >> 8); d[3] = (u8)v; }
inline u32  rd32(const u8* d) { return (u32)d[0] << 24 | (u32)d[1] << 16 | (u32)d[2] << 8 | d[3]; }
inline void scopy(char* d, const char* s, int cap) { int i = 0; for (; s && s[i] && i < cap - 1; ++i) d[i] = s[i]; if (cap) d[i] = 0; }
inline void scat(char* d, const char* s, int cap) { int n = (int)len(d); if (n < cap) scopy(d + n, s, cap - n); }
inline void scatNum(char* d, u64 v, int cap) {
    char t[24]; int k = 23; t[k] = 0;
    do t[--k] = (char)('0' + v % 10); while (v /= 10);
    scat(d, t + k, cap);
}

struct Buf {
    u8* d = nullptr;
    u64 n = 0, cap = 0, head = 0;                 // head - сколько уже забрали с начала
    bool bad = false;                             // не хватило памяти

    Buf() = default;
    Buf(const Buf&) = delete;
    Buf& operator=(const Buf&) = delete;
    ~Buf() { free(); }

    u8* p() { return d + head; }
    const u8* p() const { return d + head; }
    u64 size() const { return n - head; }

    void free() { if (d) { wipe(d, cap); memFree(d); } d = nullptr; n = cap = head = 0; }
    void clear() { n = head = 0; bad = false; }
    // Место под add байт в конце. nullptr - нет памяти.
    u8* room(u64 add) {
        if (head && head == n) n = head = 0;
        if (n + add > cap && head >= (cap >> 1)) { copy(d, d + head, n - head); n -= head; head = 0; }
        if (n + add > cap) {
            u64 want = cap ? cap * 2 : 256;
            while (want < n - head + add) want *= 2;
            u8* nd = static_cast<u8*>(memAlloc(want));
            if (!nd) { bad = true; return nullptr; }
            copy(nd, d + head, n - head);
            if (d) { wipe(d, cap); memFree(d); }
            d = nd; n -= head; head = 0; cap = want;
        }
        return d + n;
    }
    void put(const void* s, u64 k) { if (u8* t = k ? room(k) : nullptr) { copy(t, s, k); n += k; } }
    void drop(u64 k) { head += k < size() ? k : size(); }

    void byte(u8 v) { put(&v, 1); }
    void flag(bool v) { byte(v ? 1 : 0); }
    void num(u32 v) { u8 t[4]; be32(t, v); put(t, 4); }
    void num64(u64 v) { num((u32)(v >> 32)); num((u32)v); }
    void str(const void* s, u64 k) { num((u32)k); put(s, k); }
    void str(const char* s) { str(s, len(s)); }
    void str(const Buf& b) { str(b.p(), b.size()); }
    void text(const char* s) { put(s, len(s)); }
    // Большое неотрицательное число старшим байтом вперёд.
    void mpint(const u8* s, u64 k) {
        while (k && !*s) { ++s; --k; }
        bool pad = k && (*s & 0x80);
        num((u32)(k + pad));
        if (pad) byte(0);
        put(s, k);
    }
};

struct Span {
    const u8* p = nullptr;
    u64 n = 0;
    bool is(const char* s) const { return len(s) == n && (!n || !__builtin_memcmp(p, s, n)); }
    // Строка для своих нужд. false - не влезла или внутри ноль.
    bool text(char* out, int cap) const {
        if (cap) out[0] = 0;
        if (n >= (u64)cap) return false;
        for (u64 i = 0; i < n; ++i) if (!p[i]) return false;
        copy(out, p, n); out[n] = 0;
        return true;
    }
};

// Чтение: за концом всё нули, а ok становится false. Проверять в конце разбора.
struct Reader {
    const u8* p;
    u64 n;
    bool ok = true;
    Reader(const void* d, u64 k) : p(static_cast<const u8*>(d)), n(k) {}
    explicit Reader(Span s) : p(s.p), n(s.n) {}
    Span take(u64 k) {
        if (k > n) { ok = false; n = 0; return {}; }
        Span s{ p, k };
        p += k; n -= k;
        return s;
    }
    u8  byte() { Span s = take(1); return s.n ? *s.p : 0; }
    bool flag() { return byte() != 0; }
    u32 num() { Span s = take(4); return s.n ? rd32(s.p) : 0; }
    u64 num64() { u64 h = num(); return h << 32 | num(); }
    Span str() { return take(num()); }
    // Число без ведущих нулей. Отрицательные нам слать незачем.
    Span mpint() {
        Span s = str();
        if (s.n && (*s.p & 0x80)) { ok = false; return {}; }
        while (s.n && !*s.p) { ++s.p; --s.n; }
        return s;
    }
};
}
