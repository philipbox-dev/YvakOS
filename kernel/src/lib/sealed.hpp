// ЫвакОС - данные под паролем: ключ из пароля через scrypt (RFC 7914), сами данные ChaCha20 и
// Poly1305 (RFC 8439). Без зависимостей от ядра (tests/test_sealed.cpp).
//
// Начало файла: "YSEAL1\0\0", logN, r, p, 5 нулей, соль 16, nonce 12, длина 8, метка 16.
// Всё до метки тоже под её защитой: подменить настройки ключа незаметно нельзя.
#pragma once
#include "../types.h"
extern "C" {
#include "bearssl.h"
}

namespace yvak::sealed {
constexpr int HEAD = 68, TAG_AT = 52, KEY = 32, SALT = 16, NONCE = 12;
constexpr int LOG_N = 15, R = 8, P = 1;                    // 32 МБ памяти, около 0,1 с на попытку
constexpr int MAX_LOG_N = 20;

struct Params { u8 logN = LOG_N, r = R, p = P; u8 salt[SALT] = {}; };

inline void wipe(void* p, u64 n) { volatile u8* b = static_cast<volatile u8*>(p); while (n--) *b++ = 0; }
inline void put(u8* d, const void* s, u64 n) { __builtin_memcpy(d, s, n); }

inline void pbkdf2(const void* pass, u64 passLen, const u8* salt, u64 saltLen, u8* out, u64 n) {   // один проход, как нужно scrypt
    br_hmac_key_context kc;
    br_hmac_key_init(&kc, &br_sha256_vtable, pass, passLen);
    for (u32 i = 1; n; ++i) {
        br_hmac_context h;
        u8 be[4] = { (u8)(i >> 24), (u8)(i >> 16), (u8)(i >> 8), (u8)i }, t[32];
        br_hmac_init(&h, &kc, 0);
        br_hmac_update(&h, salt, saltLen);
        br_hmac_update(&h, be, 4);
        br_hmac_out(&h, t);
        u64 k = n < 32 ? n : 32;
        put(out, t, k);
        out += k; n -= k;
        wipe(t, sizeof(t));
        wipe(&h, sizeof(h));
    }
    wipe(&kc, sizeof(kc));
}

inline void salsa8(u32 b[16]) {
    u32 x[16];
    __builtin_memcpy(x, b, 64);
    auto rot = [](u32 v, int n) { return v << n | v >> (32 - n); };
    auto quarter = [&](int a, int e, int c, int d) {
        x[e] ^= rot(x[a] + x[d], 7);
        x[c] ^= rot(x[e] + x[a], 9);
        x[d] ^= rot(x[c] + x[e], 13);
        x[a] ^= rot(x[d] + x[c], 18);
    };
    for (int i = 0; i < 4; ++i) {
        quarter(0, 4, 8, 12); quarter(5, 9, 13, 1); quarter(10, 14, 2, 6); quarter(15, 3, 7, 11);
        quarter(0, 1, 2, 3); quarter(5, 6, 7, 4); quarter(10, 11, 8, 9); quarter(15, 12, 13, 14);
    }
    for (int i = 0; i < 16; ++i) b[i] += x[i];
}

// Сколько рабочей памяти просит scrypt.
inline u64 workSize(const Params& a) { return 128ull * a.r * ((1ull << a.logN) + 2 + a.p); }

// work - workSize байт, выровнено по 4.
inline bool scrypt(const void* pass, u64 passLen, const Params& a, u8* work, u8* out, u64 outLen) {
    if (!work || !a.logN || a.logN > MAX_LOG_N || !a.r || a.r > 16 || !a.p || a.p > 16) return false;
    const u64 words = 32ull * a.r, n = 1ull << a.logN, bytes = words * 4;
    u32* v = reinterpret_cast<u32*>(work);
    u32* x = v + words * n;
    u32* y = x + words;
    u8* b = reinterpret_cast<u8*>(y + words);
    auto mix = [&]() {
        u32 t[16];
        __builtin_memcpy(t, x + words - 16, 64);
        for (u64 i = 0; i < words; i += 16) {
            for (int k = 0; k < 16; ++k) t[k] ^= x[i + (u64)k];
            salsa8(t);
            u64 at = (i / 32) * 16 + (i / 16 % 2 ? words / 2 : 0);
            __builtin_memcpy(y + at, t, 64);
        }
        __builtin_memcpy(x, y, bytes);
    };
    pbkdf2(pass, passLen, a.salt, SALT, b, bytes * a.p);
    for (int i = 0; i < a.p; ++i) {
        __builtin_memcpy(x, b + bytes * (u64)i, bytes);
        for (u64 k = 0; k < n; ++k) { __builtin_memcpy(v + words * k, x, bytes); mix(); }
        for (u64 k = 0; k < n; ++k) {
            const u32* w = v + words * (x[words - 16] & (n - 1));
            for (u64 j = 0; j < words; ++j) x[j] ^= w[j];
            mix();
        }
        __builtin_memcpy(b + bytes * (u64)i, x, bytes);
    }
    pbkdf2(pass, passLen, b, bytes * a.p, out, outLen);
    wipe(work, workSize(a));
    return true;
}

inline bool readParams(const u8* f, u64 n, Params& a) {
    if (n < HEAD || __builtin_memcmp(f, "YSEAL1\0\0", 8)) return false;
    a.logN = f[8]; a.r = f[9]; a.p = f[10];
    put(a.salt, f + 16, SALT);
    u64 len;
    __builtin_memcpy(&len, f + 44, 8);
    // Чужой файл мог попросить гигабайты памяти.
    return len == n - HEAD && a.logN && a.logN <= MAX_LOG_N && a.r && a.r <= 16 && a.p && a.p <= 16;
}

// file: место HEAD + len, данные уже лежат с HEAD и шифруются на месте. nonce каждый раз новый.
inline void seal(u8* file, u64 len, const Params& a, const u8 key[KEY], const u8 nonce[NONCE]) {
    put(file, "YSEAL1\0\0", 8);
    for (int i = 8; i < 16; ++i) file[i] = 0;
    file[8] = a.logN; file[9] = a.r; file[10] = a.p;
    put(file + 16, a.salt, SALT);
    put(file + 32, nonce, NONCE);
    put(file + 44, &len, 8);
    br_poly1305_ctmul_run(key, nonce, file + HEAD, len, file, TAG_AT, file + TAG_AT, br_chacha20_ct_run, 1);
}
// Расшифровать на месте. false - пароль не тот или файл испорчен, данные стёрты.
inline bool open(u8* file, u64 n, const u8 key[KEY]) {
    u8 tag[16], bad = 0;
    br_poly1305_ctmul_run(key, file + 32, file + HEAD, n - HEAD, file, TAG_AT, tag, br_chacha20_ct_run, 0);
    for (int i = 0; i < 16; ++i) bad |= tag[i] ^ file[TAG_AT + i];
    if (bad) wipe(file + HEAD, n - HEAD);
    return !bad;
}
}
