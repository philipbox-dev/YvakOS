// ЫвакОС - криптография сетевых папок (SMB): вход NTLMv2, вывод ключей, подпись, шифрование.
// Без зависимостей от ядра (tests/test_smb.cpp).
#pragma once
#include "../types.h"
#include "../lib/sealed.hpp"
extern "C" {
#include "bearssl.h"
}

namespace yvak::net::smb {
using sealed::wipe;
inline void put(void* d, const void* s, u64 n) { __builtin_memcpy(d, s, n); }
inline void p16(u8* d, u32 v) { d[0] = (u8)v; d[1] = (u8)(v >> 8); }
inline void p32(u8* d, u32 v) { p16(d, v); p16(d + 2, v >> 16); }
inline void p64(u8* d, u64 v) { p32(d, (u32)v); p32(d + 4, (u32)(v >> 32)); }
inline u32 g16(const u8* d) { return d[0] | (u32)d[1] << 8; }
inline u32 g32(const u8* d) { return g16(d) | g16(d + 2) << 16; }
inline u64 g64(const u8* d) { return g32(d) | (u64)g32(d + 4) << 32; }
inline bool same(const u8* a, const u8* b, int n) { u8 x = 0; for (int i = 0; i < n; ++i) x |= a[i] ^ b[i]; return !x; }

// UTF-8 в UTF-16LE. Возвращает байты или -1, если не влезло либо текст испорчен.
inline int utf16(const char* s, u8* out, int cap) {
    int k = 0;
    for (const u8* p = (const u8*)s; *p;) {
        u32 c = *p++;
        int more = c < 0x80 ? 0 : c >= 0xF0 && c < 0xF8 ? 3 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xC0 && c < 0xE0 ? 1 : -1;
        if (more < 0) return -1;
        if (more) c &= 0x3Fu >> more;
        while (more--) { if ((*p & 0xC0) != 0x80) return -1; c = c << 6 | (*p++ & 0x3F); }
        if (k + (c > 0xFFFF ? 4 : 2) > cap) return -1;
        if (c > 0xFFFF) { c -= 0x10000; p16(out + k, 0xD800 | c >> 10); p16(out + k + 2, 0xDC00 | (c & 0x3FF)); k += 4; }
        else { p16(out + k, c); k += 2; }
    }
    return k;
}
// Обратно. n в байтах. Возвращает длину строки или -1, если не влезла.
inline int utf8(const u8* s, int n, char* out, int cap) {
    int k = 0;
    for (int i = 0; i + 1 < n; i += 2) {
        u32 c = g16(s + i);
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < n && g16(s + i + 2) >> 10 == 0x37) { c = 0x10000 + ((c & 0x3FF) << 10 | (g16(s + i + 2) & 0x3FF)); i += 2; }
        else if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;
        int l = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
        if (k + l >= cap) { if (cap) out[0] = 0; return -1; }
        if (l == 1) out[k++] = (char)c;
        else {
            out[k++] = (char)((l == 2 ? 0xC0 : l == 3 ? 0xE0 : 0xF0) | c >> 6 * (l - 1));
            for (int j = l - 2; j >= 0; --j) out[k++] = (char)(0x80 | (c >> 6 * j & 0x3F));
        }
    }
    if (cap) out[k] = 0;
    return k;
}
inline u32 upper(u32 c) {
    if ((c >= 'a' && c <= 'z') || (c >= 0x430 && c <= 0x44F) || (c >= 0xE0 && c <= 0xFE && c != 0xF7)) return c - 32;
    if (c >= 0x450 && c <= 0x45F) return c - 80;
    return c;
}

// MD4 (RFC 1320): нужен только как первый шаг пароля NTLM.
inline void md4(const u8* d, u32 n, u8 out[16]) {
    u32 h[4] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476 };
    u8 b[64];
    auto rot = [](u32 v, int k) { return v << k | v >> (32 - k); };
    const u32 blocks = (n + 9 + 63) / 64;
    for (u32 q = 0; q < blocks; ++q) {
        u32 x[16];
        for (u32 i = 0; i < 64; ++i) { u32 at = q * 64 + i; b[i] = at < n ? d[at] : at == n ? 0x80 : 0; }
        if (q == blocks - 1) p64(b + 56, (u64)n * 8);
        for (int i = 0; i < 16; ++i) x[i] = g32(b + i * 4);
        u32 v[4] = { h[0], h[1], h[2], h[3] };
        static const u8 S[3][4] = { { 3, 7, 11, 19 }, { 3, 5, 9, 13 }, { 3, 9, 11, 15 } };
        static const u8 K[3][16] = { { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },
                                     { 0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15 },
                                     { 0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15 } };
        for (int i = 0; i < 48; ++i) {
            int r = i / 16, a = (48 - i) & 3;
            u32 B = v[(a + 1) & 3], C = v[(a + 2) & 3], D = v[(a + 3) & 3];
            u32 f = r == 0 ? ((B & C) | (~B & D)) : r == 1 ? ((B & C) | (B & D) | (C & D)) + 0x5A827999 : (B ^ C ^ D) + 0x6ED9EBA1;
            v[a] = rot(v[a] + f + x[K[r][i & 15]], S[r][i & 3]);
        }
        for (int i = 0; i < 4; ++i) h[i] += v[i];
        wipe(x, sizeof(x));
    }
    for (int i = 0; i < 4; ++i) p32(out + i * 4, h[i]);
    wipe(b, sizeof(b));
}

inline void rc4(const u8 key[16], const u8* in, u8* out, int n) {      // обмен ключом NTLM, больше нигде
    u8 s[256];
    for (int i = 0; i < 256; ++i) s[i] = (u8)i;
    for (int i = 0, j = 0; i < 256; ++i) { j = (j + s[i] + key[i & 15]) & 255; u8 t = s[i]; s[i] = s[j]; s[j] = t; }
    for (int k = 0, i = 0, j = 0; k < n; ++k) {
        i = (i + 1) & 255; j = (j + s[i]) & 255;
        u8 t = s[i]; s[i] = s[j]; s[j] = t;
        out[k] = in[k] ^ s[(s[i] + s[j]) & 255];
    }
    wipe(s, sizeof(s));
}

struct Part { const void* p; u64 n; };
template <int N> void hmac(const br_hash_class* h, const void* key, u64 kn, const Part (&parts)[N], u8* out, u64 outLen = 0) {
    br_hmac_key_context kc; br_hmac_context c;
    br_hmac_key_init(&kc, h, key, kn);
    br_hmac_init(&c, &kc, outLen);
    for (const Part& q : parts) br_hmac_update(&c, q.p, q.n);
    br_hmac_out(&c, out);
    wipe(&kc, sizeof(kc)); wipe(&c, sizeof(c));
}

// Ключ из ключа сеанса (SP800-108). Метка вместе с завершающим нулём.
inline void derive(const u8 key[16], const char* label, u64 labelN, const void* ctx, u64 ctxN, u8 out[16]) {
    const u8 one[4] = { 0, 0, 0, 1 }, zero[1] = { 0 }, bits[4] = { 0, 0, 0, 128 };
    u8 t[32];
    hmac(&br_sha256_vtable, key, 16, { { one, 4 }, { label, labelN }, { zero, 1 }, { ctx, ctxN }, { bits, 4 } }, t);
    put(out, t, 16);
    wipe(t, 32);
}

// AES-CMAC (RFC 4493).
inline void cmac(const u8 key[16], const u8* d, u64 n, u8 out[16]) {
    br_aes_ct64_ctrcbc_keys k;
    br_aes_ct64_ctrcbc_init(&k, key, 16);
    u8 sub[16] = {}, last[16] = {}, x[16] = {};
    u8 zero[16] = {};
    br_aes_ct64_ctrcbc_mac(&k, sub, zero, 16);
    auto twice = [](u8* b) { u8 c = b[0] >> 7; for (int i = 0; i < 15; ++i) b[i] = (u8)(b[i] << 1 | b[i + 1] >> 7); b[15] = (u8)(b[15] << 1 ^ (c ? 0x87 : 0)); };
    twice(sub);
    u64 full = n ? (n - 1) / 16 : 0, rest = n - full * 16;
    if (rest != 16) { twice(sub); last[rest] = 0x80; }
    put(last, d + full * 16, rest);
    for (int i = 0; i < 16; ++i) last[i] ^= sub[i];
    if (full) br_aes_ct64_ctrcbc_mac(&k, x, d, full * 16);
    br_aes_ct64_ctrcbc_mac(&k, x, last, 16);
    put(out, x, 16);
    wipe(&k, sizeof(k)); wipe(sub, 16); wipe(last, 16);
}

// Шифрование сообщения на месте: gcm - AES-128-GCM, иначе AES-128-CCM. tag пишется или сверяется.
inline bool crypt(bool gcm, bool encrypt, const u8 key[16], const u8* nonce, const u8* aad, u64 aadN, u8* d, u64 n, u8 tag[16]) {
    bool ok = true;
    if (gcm) {
        br_aes_ct64_ctr_keys k; br_gcm_context c;
        br_aes_ct64_ctr_init(&k, key, 16);
        br_gcm_init(&c, &k.vtable, br_ghash_ctmul64);
        br_gcm_reset(&c, nonce, 12);
        br_gcm_aad_inject(&c, aad, aadN);
        br_gcm_flip(&c);
        br_gcm_run(&c, encrypt, d, n);
        if (encrypt) br_gcm_get_tag(&c, tag); else ok = br_gcm_check_tag(&c, tag);
        wipe(&k, sizeof(k)); wipe(&c, sizeof(c));
    } else {
        br_aes_ct64_ctrcbc_keys k; br_ccm_context c;
        br_aes_ct64_ctrcbc_init(&k, key, 16);
        br_ccm_init(&c, &k.vtable);
        if (!br_ccm_reset(&c, nonce, 11, aadN, n, 16)) return false;
        br_ccm_aad_inject(&c, aad, aadN);
        br_ccm_flip(&c);
        br_ccm_run(&c, encrypt, d, n);
        if (encrypt) br_ccm_get_tag(&c, tag); else ok = br_ccm_check_tag(&c, tag);
        wipe(&k, sizeof(k)); wipe(&c, sizeof(c));
    }
    return ok;
}

// ---- NTLMSSP ----
constexpr u32 NTLM_FLAGS = 0x00000001 /* Unicode */ | 0x4 /* просим имя сервера */ | 0x10 /* подпись */ | 0x200 /* NTLM */ |
                           0x8000 | 0x80000 /* сеансовая защита */ | 0x800000 | 0x20000000 /* 128 бит */ | 0x40000000 /* обмен ключом */;
constexpr int NTLM_NEGOTIATE = 32, NTLM_CAP = 3072;

inline int ntlmHello(u8* o) {
    __builtin_memset(o, 0, NTLM_NEGOTIATE);
    put(o, "NTLMSSP\0", 8); p32(o + 8, 1); p32(o + 12, NTLM_FLAGS);
    return NTLM_NEGOTIATE;
}

struct Challenge { u8 nonce[8]; u32 flags; const u8* info; int infoN; u64 stamp; char computer[64]; };
inline bool ntlmChallenge(const u8* d, int n, Challenge& c) {
    if (n < 48 || __builtin_memcmp(d, "NTLMSSP\0", 8) || g32(d + 8) != 2) return false;
    c.flags = g32(d + 20);
    put(c.nonce, d + 24, 8);
    c.infoN = (int)g16(d + 40); c.stamp = 0; c.computer[0] = 0;
    u32 at = g32(d + 44);
    if (at > (u32)n || (u32)c.infoN > (u32)n - at) return false;
    c.info = d + at;
    for (int i = 0; i + 4 <= c.infoN;) {
        u32 id = g16(c.info + i), l = g16(c.info + i + 2);
        if (!id || i + 4 + (int)l > c.infoN) break;
        if (id == 7 && l == 8) c.stamp = g64(c.info + i + 4);
        if (id == 1) utf8(c.info + i + 4, (int)l, c.computer, sizeof(c.computer));
        i += 4 + (int)l;
    }
    return true;
}

// Ключ NTLMv2 из пароля. Имя переводится в верхний регистр, домен остаётся как есть.
inline bool ntlmKey(const char* user, const char* domain, const char* pass, u8 out[16]) {
    u8 w[512], h[16];
    int n = utf16(pass, w, sizeof(w));
    if (n < 0) return false;
    md4(w, (u32)n, h);
    wipe(w, sizeof(w));
    n = utf16(user, w, 256);
    if (n < 0) return false;
    for (int i = 0; i < n; i += 2) p16(w + i, upper(g16(w + i)));
    int k = utf16(domain, w + n, 256);
    if (k < 0) return false;
    hmac(&br_md5_vtable, h, 16, { { w, (u64)(n + k) } }, out);
    wipe(h, 16);
    return true;
}

// Ответ на вызов сервера. rnd: 8 байт вызова и 16 байт ключа сеанса. stamp - время Windows, если
// сервер своего не прислал. Пустое имя - вход без имени. Возвращает длину или -1.
inline int ntlmAnswer(const Challenge& c, const u8* hello, int helloN, const u8* chal, int chalN, const char* user, const char* domain,
                      const char* pass, const u8 rnd[24], u64 stamp, u8* o, int cap, u8 session[16]) {
    const bool anon = !user[0];
    u8 key[16], proof[16], base[16] = {};
    if (cap < NTLM_CAP || c.infoN > 1024) return -1;
    __builtin_memset(o, 0, 88);
    put(o, "NTLMSSP\0", 8); p32(o + 8, 3);
    int at = 88;                                    // заголовок, версия, место под проверку MIC
    auto field = [&](int f, int n) { p16(o + f, (u32)n); p16(o + f + 2, (u32)n); p32(o + f + 4, (u32)at); at += n; };
    auto text = [&](int f, const char* s) { int n = utf16(s, o + at, 512); if (n < 0) return false; field(f, n); return true; };
    if (!text(28, domain) || !text(36, user) || !text(44, "YVAKOS")) return -1;
    if (anon) { o[at] = 0; field(12, 1); field(20, 0); }
    else {
        if (!ntlmKey(user, domain, pass, key)) return -1;
        __builtin_memset(o + at, 0, 24);
        field(12, 24);                              // ответ LM: нули, раз есть время сервера
        u8* nt = o + at; u8* blob = nt + 16;
        int n = 0;
        blob[0] = blob[1] = 1; __builtin_memset(blob + 2, 0, 6);
        p64(blob + 8, c.stamp ? c.stamp : stamp); put(blob + 16, rnd, 8); p32(blob + 24, 0);
        n = 28;
        for (int i = 0; i + 4 <= c.infoN;) {
            u32 id = g16(c.info + i); int l = (int)g16(c.info + i + 2);
            if (!id || i + 4 + l > c.infoN) break;
            if (id != 6) { put(blob + n, c.info + i, (u64)(4 + l)); n += 4 + l; }
            i += 4 + l;
        }
        p16(blob + n, 6); p16(blob + n + 2, 4); p32(blob + n + 4, 2); n += 8;      // "есть проверка MIC"
        p32(blob + n, 0); p32(blob + n + 4, 0); n += 8;
        hmac(&br_md5_vtable, key, 16, { { c.nonce, 8 }, { blob, (u64)n } }, proof);
        put(nt, proof, 16);
        hmac(&br_md5_vtable, key, 16, { { proof, 16 } }, base);
        field(20, 16 + n);
    }
    u32 flags = c.flags & NTLM_FLAGS;
    if (anon) flags |= 0x800;
    if (flags & 0x40000000) { put(session, rnd + 8, 16); rc4(base, session, o + at, 16); field(52, 16); }
    else { put(session, base, 16); field(52, 0); }
    p32(o + 60, flags);
    if (!anon) {
        u8 mic[16];
        hmac(&br_md5_vtable, session, 16, { { hello, (u64)helloN }, { chal, (u64)chalN }, { o, (u64)at } }, mic);
        put(o + 72, mic, 16);
    }
    wipe(key, 16); wipe(base, 16);
    return at;
}
}
