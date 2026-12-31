// ЫвакОС - SSH: шифры пакетов, хеши, подписи (см. crypt.hpp). Ed25519 и X25519 из TweetNaCl,
// остальное из BearSSL. chacha20-poly1305@openssh.com по PROTOCOL.chacha20poly1305 OpenSSH.
#include "crypt.hpp"
extern "C" {
#include "bearssl.h"
int crypto_sign_ed25519_tweet(unsigned char*, unsigned long long*, const unsigned char*, unsigned long long, const unsigned char*);
int crypto_sign_ed25519_tweet_open(unsigned char*, unsigned long long*, const unsigned char*, unsigned long long, const unsigned char*);
int crypto_sign_ed25519_tweet_keypair(unsigned char*, unsigned char*);
int crypto_scalarmult_curve25519_tweet(unsigned char*, const unsigned char*, const unsigned char*);
int crypto_scalarmult_curve25519_tweet_base(unsigned char*, const unsigned char*);
void randombytes(unsigned char* d, unsigned long long n) { yvak::net::ssh::randomBytes(d, (int)n); }
}

namespace yvak::net::ssh {
namespace {
u64 le64(const u8* p) { u64 v; __builtin_memcpy(&v, p, 8); return v; }

// Старый вариант ChaCha20: счётчик 64 бита и nonce 64 бита (номер пакета).
void chacha(const u8 key[32], u32 seq, u32 counter, u8* d, u64 n) {
    u8 iv[12] = {};
    be32(iv + 8, seq);
    br_chacha20_ct_run(key, iv, counter, d, n);
}
void chachaTag(const u8 key[32], u32 seq, const u8* d, u64 n, u8 tag[16]) {
    u8 one[32] = {};
    chacha(key, seq, 0, one, sizeof(one));
    poly1305(one, d, n, tag);
    wipe(one, sizeof(one));
}
}

void sha256(const void* d, u64 n, u8 out[HASH]) {
    br_sha256_context h;
    br_sha256_init(&h);
    br_sha256_update(&h, d, n);
    br_sha256_out(&h, out);
}

// Poly1305 частями по 44, 44 и 42 бита.
void poly1305(const u8 key[32], const u8* d, u64 n, u8 tag[16]) {
    using u128 = unsigned __int128;
    constexpr u64 M44 = 0xFFFFFFFFFFF, M42 = 0x3FFFFFFFFFF;
    u64 t0 = le64(key), t1 = le64(key + 8);
    u64 r0 = t0 & 0xFFC0FFFFFFF, r1 = (t0 >> 44 | t1 << 20) & 0xFFFFFC0FFFF, r2 = (t1 >> 24) & 0x00FFFFFFC0F;
    u64 s1 = r1 * 20, s2 = r2 * 20, h0 = 0, h1 = 0, h2 = 0, c;
    while (n) {
        u8 last[16] = {};
        u64 hi = 1ull << 40;
        const u8* m = d;
        u64 k = n < 16 ? n : 16;
        if (k < 16) { copy(last, d, k); last[k] = 1; m = last; hi = 0; }
        d += k; n -= k;
        t0 = le64(m); t1 = le64(m + 8);
        h0 += t0 & M44; h1 += (t0 >> 44 | t1 << 20) & M44; h2 += ((t1 >> 24) & M42) | hi;
        u128 d0 = (u128)h0 * r0 + (u128)h1 * s2 + (u128)h2 * s1;
        u128 d1 = (u128)h0 * r1 + (u128)h1 * r0 + (u128)h2 * s2;
        u128 d2 = (u128)h0 * r2 + (u128)h1 * r1 + (u128)h2 * r0;
        c = (u64)(d0 >> 44); h0 = (u64)d0 & M44; d1 += c;
        c = (u64)(d1 >> 44); h1 = (u64)d1 & M44; d2 += c;
        c = (u64)(d2 >> 42); h2 = (u64)d2 & M42;
        h0 += c * 5; c = h0 >> 44; h0 &= M44; h1 += c;
    }
    for (int i = 0; i < 2; ++i) {
        c = h1 >> 44; h1 &= M44; h2 += c;
        c = h2 >> 42; h2 &= M42; h0 += c * 5;
        c = h0 >> 44; h0 &= M44; h1 += c;
    }
    u64 g0 = h0 + 5; c = g0 >> 44; g0 &= M44;
    u64 g1 = h1 + c; c = g1 >> 44; g1 &= M44;
    u64 g2 = h2 + c - (1ull << 42);
    u64 pick = (g2 >> 63) - 1;                    // все единицы, если h не меньше модуля
    h0 = (h0 & ~pick) | (g0 & pick); h1 = (h1 & ~pick) | (g1 & pick); h2 = (h2 & ~pick) | (g2 & pick);
    u64 lo = h0 | h1 << 44, up = h1 >> 20 | h2 << 24;
    u128 f = (u128)lo + le64(key + 16);
    lo = (u64)f;
    up += le64(key + 24) + (u64)(f >> 64);
    __builtin_memcpy(tag, &lo, 8);
    __builtin_memcpy(tag + 8, &up, 8);
}

void Direction::aes(u8* d, u64 n) {
    br_aes_ct64_ctrcbc_keys k;
    br_aes_ct64_ctrcbc_init(&k, key, (size_t)keyBytes(cipher));
    br_aes_ct64_ctrcbc_ctr(&k, iv, d, n);
    wipe(&k, sizeof(k));
}
void Direction::hmac(const u8* d, u64 n, u8 out[32]) const {
    br_hmac_key_context kc;
    br_hmac_context h;
    u8 s[4];
    be32(s, seq);
    br_hmac_key_init(&kc, &br_sha256_vtable, mac, sizeof(mac));
    br_hmac_init(&h, &kc, 0);
    br_hmac_update(&h, s, 4);
    br_hmac_update(&h, d, n);
    br_hmac_out(&h, out);
    wipe(&kc, sizeof(kc));
}

void Direction::seal(u8* pkt, u64 n) {
    if (cipher == Cipher::CHACHA) {
        chacha(key + 32, seq, 0, pkt, 4);
        chacha(key, seq, 1, pkt + 4, n);
        chachaTag(key, seq, pkt, 4 + n, pkt + 4 + n);
    } else if (cipher != Cipher::NONE) {
        if (!etm) hmac(pkt, 4 + n, pkt + 4 + n);
        if (etm) aes(pkt + 4, n); else aes(pkt, 4 + n);
        if (etm) hmac(pkt, 4 + n, pkt + 4 + n);
    }
    ++seq; ++packets; bytes += 4 + n;
}
u32 Direction::length(u8* pkt) {
    if (cipher == Cipher::CHACHA) {
        u8 t[4];
        copy(t, pkt, 4);
        chacha(key + 32, seq, 0, t, 4);
        return rd32(t);
    }
    if (cipher != Cipher::NONE && !etm) aes(pkt, 16);
    return rd32(pkt);
}
bool Direction::open(u8* pkt, u64 n) {
    u8 want[32];
    bool ok = true;
    if (cipher == Cipher::CHACHA) {
        chachaTag(key, seq, pkt, 4 + n, want);
        ok = same(want, pkt + 4 + n, 16);
        if (ok) chacha(key, seq, 1, pkt + 4, n);
    } else if (cipher != Cipher::NONE) {
        if (!etm) aes(pkt + 16, n - 12);
        hmac(pkt, 4 + n, want);
        ok = same(want, pkt + 4 + n, 32);
        if (ok && etm) aes(pkt + 4, n);
    }
    ++seq; ++packets; bytes += 4 + n;
    return ok;
}

void dhPublic(u8 pub[32], const u8 secret[32]) { crypto_scalarmult_curve25519_tweet_base(pub, secret); }
bool dhShared(u8 out[32], const u8 secret[32], const u8 peer[32]) {
    static const u8 zero[32] = {};
    crypto_scalarmult_curve25519_tweet(out, secret, peer);
    return !same(out, zero, 32);
}

void edKeypair(u8 pub[32], u8 secret[64]) { crypto_sign_ed25519_tweet_keypair(pub, secret); }
bool edSign(u8 sig[64], const void* d, u64 n, const u8 secret[64]) {
    u8* t = static_cast<u8*>(memAlloc(n + 64));
    if (!t) return false;
    unsigned long long k = 0;
    crypto_sign_ed25519_tweet(t, &k, static_cast<const u8*>(d), n, secret);
    copy(sig, t, 64);
    wipe(t, n + 64);
    memFree(t);
    return true;
}
bool edVerify(const u8 sig[64], const void* d, u64 n, const u8 pub[32]) {
    u8* t = static_cast<u8*>(memAlloc((n + 64) * 2));
    if (!t) return false;
    copy(t, sig, 64);
    copy(t + 64, d, n);
    unsigned long long k = 0;
    bool ok = crypto_sign_ed25519_tweet_open(t + n + 64, &k, t, n + 64, pub) == 0;
    memFree(t);
    return ok;
}

bool inList(Span list, Span name) {
    for (u64 at = 0; at <= list.n;) {
        u64 e = at;
        while (e < list.n && list.p[e] != ',') ++e;
        if (name.n && e - at == name.n && !__builtin_memcmp(list.p + at, name.p, name.n)) return true;
        at = e + 1;
    }
    return false;
}

namespace {
bool rsaVerify(Reader& key, bool big, Span sig, const void* d, u64 n) {
    static const u8 OID256[] = { 9, 0x60, 0x86, 0x48, 1, 0x65, 3, 4, 2, 1 };
    static const u8 OID512[] = { 9, 0x60, 0x86, 0x48, 1, 0x65, 3, 4, 2, 3 };
    Span e = key.mpint(), m = key.mpint();
    if (!key.ok || key.n || m.n < 256 || m.n > 1024 || !e.n || e.n > 8 || sig.n > m.n) return false;
    u8 mod[1024], x[1024] = {}, ex[8], want[64], got[64];
    copy(mod, m.p, m.n); copy(ex, e.p, e.n);
    copy(x + (m.n - sig.n), sig.p, sig.n);
    br_rsa_public_key pk{ mod, (size_t)m.n, ex, (size_t)e.n };
    u64 h = big ? 64 : 32;
    if (big) {
        br_sha512_context c;
        br_sha512_init(&c); br_sha512_update(&c, d, n); br_sha512_out(&c, want);
    } else sha256(d, n, want);
    return br_rsa_i31_pkcs1_vrfy(x, m.n, big ? OID512 : OID256, h, &pk, got) && same(want, got, h);
}
bool ecVerify(Reader& key, Span sig, const void* d, u64 n) {
    Span curve = key.str(), q = key.str();
    if (!key.ok || key.n || !curve.is("nistp256") || q.n != 65 || q.p[0] != 4) return false;
    Reader s(sig);
    Span a = s.mpint(), b = s.mpint();
    if (!s.ok || s.n || !a.n || !b.n || a.n > 32 || b.n > 32) return false;
    u8 raw[64] = {}, h[32], point[65];
    copy(raw + 32 - a.n, a.p, a.n);
    copy(raw + 64 - b.n, b.p, b.n);
    copy(point, q.p, 65);
    sha256(d, n, h);
    br_ec_public_key pk{ BR_EC_secp256r1, point, 65 };
    return br_ecdsa_i31_vrfy_raw(&br_ec_p256_m31, h, 32, &pk, raw, 64) == 1;
}
}

bool verify(Span key, Span alg, Span sig, const void* d, u64 n) {
    Reader k(key), s(sig);
    Span kind = k.str(), name = s.str(), raw = s.str();
    if (!k.ok || !s.ok || s.n || name.n != alg.n || __builtin_memcmp(name.p, alg.p, alg.n)) return false;
    if (name.is("ssh-ed25519")) {
        Span pub = k.str();
        return kind.is("ssh-ed25519") && k.ok && !k.n && pub.n == 32 && raw.n == 64 && edVerify(raw.p, d, n, pub.p);
    }
    if (name.is("ecdsa-sha2-nistp256")) return kind.is("ecdsa-sha2-nistp256") && ecVerify(k, raw, d, n);
    bool big = name.is("rsa-sha2-512");
    return (big || name.is("rsa-sha2-256")) && kind.is("ssh-rsa") && rsaVerify(k, big, raw, d, n);
}
bool keyKind(Span key, char* out, int cap) {
    Reader r(key);
    Span k = r.str();
    return r.ok && (k.is("ssh-ed25519") || k.is("ssh-rsa") || k.is("ecdsa-sha2-nistp256")) && k.text(out, cap);
}
}
