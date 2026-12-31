// ЫвакОС - Bluetooth: шифры сопряжения LE.
extern "C" {
#include "bearssl.h"
}
#include "crypt.hpp"
#include "../../lib/string.h"

namespace yvak::net::bt {
namespace {
void rev(u8* d, const u8* s, int n) { for (int i = 0; i < n; ++i) d[i] = s[n - 1 - i]; }

// Старшим байтом вперёд, как в FIPS 197.
void aesBe(const u8 key[16], const u8 in[16], u8 out[16]) {
    br_aes_ct64_cbcenc_keys k;
    br_aes_ct64_cbcenc_init(&k, key, 16);
    u8 iv[16] = {};
    memcpy(out, in, 16);
    br_aes_ct64_cbcenc_run(&k, iv, out, 16);
}

void shl(u8 b[16]) {
    const bool top = b[0] & 0x80;
    for (int i = 0; i < 16; ++i) b[i] = (u8)((b[i] << 1) | (i < 15 ? b[i + 1] >> 7 : 0));
    if (top) b[15] ^= 0x87;
}

void cmac(const u8 key[16], const u8* m, int n, u8 out[16]) {      // RFC 4493
    u8 k[16], x[16] = {}, zero[16] = {};
    aesBe(key, zero, k);
    shl(k);
    const bool whole = n > 0 && n % 16 == 0;
    if (!whole) shl(k);
    const int blocks = n ? (n + 15) / 16 : 1;
    for (int b = 0; b < blocks; ++b) {
        for (int i = 0; i < 16; ++i) {
            const int at = b * 16 + i;
            if (at < n) x[i] ^= m[at]; else if (at == n) x[i] ^= 0x80;
            if (b == blocks - 1) x[i] ^= k[i];
        }
        u8 t[16];
        aesBe(key, x, t);
        memcpy(x, t, 16);
    }
    memcpy(out, x, 16);
}

int putAddr(u8* m, u8 type, const u8 a[6]) { m[0] = type; rev(m + 1, a, 6); return 7; }
}

void aes(const u8 key[16], const u8 in[16], u8 out[16]) {
    u8 k[16], i[16], o[16];
    rev(k, key, 16); rev(i, in, 16);
    aesBe(k, i, o);
    rev(out, o, 16);
}

void c1(const u8 tk[16], const u8 r[16], const u8 preq[7], const u8 pres[7], u8 iat, const u8 ia[6], u8 rat, const u8 ra[6], u8 out[16]) {
    u8 p[16];
    p[0] = iat; p[1] = rat;
    memcpy(p + 2, preq, 7); memcpy(p + 9, pres, 7);
    for (int i = 0; i < 16; ++i) p[i] ^= r[i];
    u8 t[16];
    aes(tk, p, t);
    for (int i = 0; i < 6; ++i) { t[i] ^= ra[i]; t[i + 6] ^= ia[i]; }
    aes(tk, t, out);
}

void s1(const u8 tk[16], const u8 srand[16], const u8 mrand[16], u8 out[16]) {
    u8 r[16];
    memcpy(r, mrand, 8); memcpy(r + 8, srand, 8);
    aes(tk, r, out);
}

bool p256Pair(u8 secret[32], u8 x[32], u8 y[32]) {
    u8 k[32], p[65];
    secret[31] &= 0x7F; secret[0] |= 1;                  // заведомо меньше порядка группы и не ноль
    rev(k, secret, 32);
    if (br_ec_p256_m31.mulgen(p, k, 32, BR_EC_secp256r1) != 65) return false;
    rev(x, p + 1, 32); rev(y, p + 33, 32);
    return true;
}

bool p256Shared(const u8 secret[32], const u8 x[32], const u8 y[32], u8 out[32]) {
    u8 k[32], p[65];
    rev(k, secret, 32);
    p[0] = 4; rev(p + 1, x, 32); rev(p + 33, y, 32);
    if (!br_ec_p256_m31.mul(p, 65, k, 32, BR_EC_secp256r1)) return false;
    rev(out, p + 1, 32);
    return true;
}

void f4(const u8 u[32], const u8 v[32], const u8 x[16], u8 z, u8 out[16]) {
    u8 m[65], k[16], o[16];
    rev(m, u, 32); rev(m + 32, v, 32); m[64] = z;
    rev(k, x, 16);
    cmac(k, m, 65, o);
    rev(out, o, 16);
}

void f5(const u8 w[32], const u8 n1[16], const u8 n2[16], u8 at1, const u8 a1[6], u8 at2, const u8 a2[6], u8 mac[16], u8 ltk[16]) {
    static const u8 SALT[16] = { 0x6C, 0x88, 0x83, 0x91, 0xAA, 0xF5, 0xA5, 0x38, 0x60, 0x37, 0x0B, 0xDB, 0x5A, 0x60, 0x83, 0xBE };
    u8 wb[32], t[16], m[53], o[16];
    rev(wb, w, 32);
    cmac(SALT, wb, 32, t);
    m[0] = 0; memcpy(m + 1, "btle", 4);
    rev(m + 5, n1, 16); rev(m + 21, n2, 16);
    putAddr(m + 37, at1, a1); putAddr(m + 44, at2, a2);
    m[51] = 1; m[52] = 0;
    cmac(t, m, 53, o); rev(mac, o, 16);
    m[0] = 1;
    cmac(t, m, 53, o); rev(ltk, o, 16);
}

void f6(const u8 w[16], const u8 n1[16], const u8 n2[16], const u8 r[16], const u8 io[3], u8 at1, const u8 a1[6], u8 at2, const u8 a2[6], u8 out[16]) {
    u8 m[65], k[16], o[16];
    rev(k, w, 16);
    rev(m, n1, 16); rev(m + 16, n2, 16); rev(m + 32, r, 16); rev(m + 48, io, 3);
    putAddr(m + 51, at1, a1); putAddr(m + 58, at2, a2);
    cmac(k, m, 65, o);
    rev(out, o, 16);
}

u32 g2(const u8 u[32], const u8 v[32], const u8 x[16], const u8 y[16]) {
    u8 m[80], k[16], o[16];
    rev(m, u, 32); rev(m + 32, v, 32); rev(m + 64, y, 16);
    rev(k, x, 16);
    cmac(k, m, 80, o);
    return (((u32)o[12] << 24) | ((u32)o[13] << 16) | ((u32)o[14] << 8) | o[15]) % 1000000u;
}

bool resolves(const u8 irk[16], const u8 a[6]) {
    if ((a[5] & 0xC0) != 0x40) return false;
    u8 r[16] = { a[3], a[4], a[5] }, o[16];
    aes(irk, r, o);
    return !memcmp(o, a, 3);
}
}
