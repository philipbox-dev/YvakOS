// ЫвакОС - пароль входа. Хранится не он, а scrypt от него со своей случайной солью:
//   s1$<logN>$<соль 32 знака>$<сумма 64 знака>
// Без зависимостей от ядра: то же пишет прошивальщик (tests/test_preset.cpp).
#pragma once
#include "sealed.hpp"

namespace yvak::passhash {
constexpr int CAP = 3 + 3 + 33 + 65;                       // вместе с нулём в конце
constexpr int SALT = sealed::SALT;

inline u64 workSize() { return sealed::workSize(sealed::Params{}); }

inline void hex(const u8* p, int n, char*& out) {
    for (int i = 0; i < n; ++i) { *out++ = "0123456789abcdef"[p[i] >> 4]; *out++ = "0123456789abcdef"[p[i] & 15]; }
}
inline bool unhex(const char*& s, int n, u8* out) {
    for (int i = 0; i < n * 2; ++i, ++s) {
        int v = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'a' && *s <= 'f' ? *s - 'a' + 10 : -1;
        if (v < 0) return false;
        out[i / 2] = (u8)(i & 1 ? out[i / 2] | v : v << 4);
    }
    return true;
}
inline u64 length(const char* s) { u64 n = 0; while (s[n]) ++n; return n; }

// work - workSize() байт, salt - случайные.
inline bool make(const char* pass, const u8 salt[SALT], u8* work, char out[CAP]) {
    sealed::Params p;
    sealed::put(p.salt, salt, SALT);
    u8 sum[32];
    out[0] = 0;
    if (!sealed::scrypt(pass, length(pass), p, work, sum, sizeof(sum))) return false;
    char* o = out;
    *o++ = 's'; *o++ = '1'; *o++ = '$';
    *o++ = (char)('0' + p.logN / 10); *o++ = (char)('0' + p.logN % 10); *o++ = '$';
    hex(salt, SALT, o); *o++ = '$';
    hex(sum, 32, o); *o = 0;
    return true;
}
struct Stored { sealed::Params p; u8 sum[32]; };
inline bool parse(const char* s, Stored& r) {
    if (s[0] != 's' || s[1] != '1' || s[2] != '$') return false;
    s += 3;
    if (s[0] < '0' || s[0] > '9' || s[1] < '0' || s[1] > '9' || s[2] != '$') return false;
    r.p.logN = (u8)((s[0] - '0') * 10 + s[1] - '0');
    s += 3;
    if (r.p.logN != sealed::LOG_N || !unhex(s, SALT, r.p.salt) || *s++ != '$') return false;
    return unhex(s, 32, r.sum) && !*s;
}
inline bool valid(const char* s) { Stored r; return parse(s, r); }
inline bool check(const char* pass, const char* stored, u8* work) {
    Stored r;
    u8 sum[32];
    if (!parse(stored, r) || !sealed::scrypt(pass, length(pass), r.p, work, sum, sizeof(sum))) return false;
    u8 x = 0;
    for (int i = 0; i < 32; ++i) x |= (u8)(sum[i] ^ r.sum[i]);
    return !x;
}
}
