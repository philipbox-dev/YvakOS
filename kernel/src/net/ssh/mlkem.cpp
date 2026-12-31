// ЫвакОС - ML-KEM-768 (см. mlkem.hpp). Написано по FIPS 203 и FIPS 202, секретные данные не
// влияют ни на ветвления, ни на адреса.
#include "mlkem.hpp"

namespace yvak::net::ssh::mlkem {
namespace {
constexpr int N = 256, K = 3, Q = 3329, POLY = 384, DU = 10, DV = 4;

struct Keccak {
    u64 s[25] = {};
    int rate, at = 0;
    explicit Keccak(int r) : rate(r) {}
    ~Keccak() { wipe(s, sizeof(s)); }
    static u64 rol(u64 v, int n) { return n ? v << n | v >> (64 - n) : v; }
    void mix() {
        static const u64 RC[24] = {
            0x0000000000000001, 0x0000000000008082, 0x800000000000808A, 0x8000000080008000, 0x000000000000808B, 0x0000000080000001,
            0x8000000080008081, 0x8000000000008009, 0x000000000000008A, 0x0000000000000088, 0x0000000080008009, 0x000000008000000A,
            0x000000008000808B, 0x800000000000008B, 0x8000000000008089, 0x8000000000008003, 0x8000000000008002, 0x8000000000000080,
            0x000000000000800A, 0x800000008000000A, 0x8000000080008081, 0x8000000000008080, 0x0000000080000001, 0x8000000080008008 };
        static const u8 ROT[24] = { 1, 3, 6, 10, 15, 21, 28, 36, 45, 55, 2, 14, 27, 41, 56, 8, 25, 43, 62, 18, 39, 61, 20, 44 };
        static const u8 PI[24] = { 10, 7, 11, 17, 18, 3, 5, 16, 8, 21, 24, 4, 15, 23, 19, 13, 12, 2, 20, 14, 22, 9, 6, 1 };
        for (u64 rc : RC) {
            u64 c[5], t;
            for (int i = 0; i < 5; ++i) c[i] = s[i] ^ s[i + 5] ^ s[i + 10] ^ s[i + 15] ^ s[i + 20];
            for (int i = 0; i < 5; ++i) { t = c[(i + 4) % 5] ^ rol(c[(i + 1) % 5], 1); for (int j = 0; j < 25; j += 5) s[j + i] ^= t; }
            t = s[1];
            for (int i = 0; i < 24; ++i) { u64 x = s[PI[i]]; s[PI[i]] = rol(t, ROT[i]); t = x; }
            for (int j = 0; j < 25; j += 5) {
                for (int i = 0; i < 5; ++i) c[i] = s[j + i];
                for (int i = 0; i < 5; ++i) s[j + i] = c[i] ^ (~c[(i + 1) % 5] & c[(i + 2) % 5]);
            }
            s[0] ^= rc;
        }
    }
    void flip(int i, u8 v) { s[i / 8] ^= (u64)v << (8 * (i % 8)); }
    Keccak& add(const void* d, u64 n) {
        const u8* p = static_cast<const u8*>(d);
        while (n--) { flip(at++, *p++); if (at == rate) { mix(); at = 0; } }
        return *this;
    }
    void end(u8 pad) { flip(at, pad); flip(rate - 1, 0x80); mix(); at = 0; }
    void get(u8* o, u64 n) { while (n--) { if (at == rate) { mix(); at = 0; } *o++ = (u8)(s[at / 8] >> (8 * (at % 8))); ++at; } }
};
void sha3_512(const void* a, u64 n, const void* b, u64 k, u8 out[64]) { Keccak h(72); h.add(a, n).add(b, k); h.end(6); h.get(out, 64); }

struct Poly { i16 c[N]; };
struct Vec { Poly p[K]; };

// Остаток от деления на Q без деления: v до 2^26.
i16 mod(u32 v) {
    u32 t = (u32)(((u64)v * 1290167) >> 32);      // 2^32 / 3329
    v -= t * Q;
    v -= Q & (u32)-(i32)(v >= (u32)Q);
    return (i16)v;
}
i16 mul(i16 a, i16 b) { return mod((u32)a * (u32)b); }
i16 plus(i16 a, i16 b) { i32 v = a + b - Q; return (i16)(v + (Q & (v >> 31))); }
i16 minus(i16 a, i16 b) { i32 v = a - b; return (i16)(v + (Q & (v >> 31))); }

// Степени 17 в порядке перевёрнутых битов и нечётные для умножения пар.
struct Zetas {
    i16 z[128], g[128];
    constexpr Zetas() : z(), g() {
        auto rev = [](int i) { int r = 0; for (int b = 0; b < 7; ++b) r |= (i >> b & 1) << (6 - b); return r; };
        auto pw = [](int e) { int r = 1; for (int i = 0; i < e; ++i) r = r * 17 % Q; return (i16)r; };
        for (int i = 0; i < 128; ++i) { z[i] = pw(rev(i)); g[i] = pw(2 * rev(i) + 1); }
    }
};
constexpr Zetas ZT;

void ntt(Poly& f) {
    int k = 1;
    for (int l = 128; l >= 2; l /= 2) for (int s = 0; s < N; s += 2 * l) {
        i16 z = ZT.z[k++];
        for (int j = s; j < s + l; ++j) { i16 t = mul(z, f.c[j + l]); f.c[j + l] = minus(f.c[j], t); f.c[j] = plus(f.c[j], t); }
    }
}
void unntt(Poly& f) {
    int k = 127;
    for (int l = 2; l <= 128; l *= 2) for (int s = 0; s < N; s += 2 * l) {
        i16 z = ZT.z[k--];
        for (int j = s; j < s + l; ++j) { i16 t = f.c[j]; f.c[j] = plus(t, f.c[j + l]); f.c[j + l] = mul(z, minus(f.c[j + l], t)); }
    }
    for (i16& c : f.c) c = mul(c, 3303);
}
// r += a * b
void addMul(Poly& r, const Poly& a, const Poly& b) {
    for (int i = 0; i < 128; ++i) {
        i16 a0 = a.c[2 * i], a1 = a.c[2 * i + 1], b0 = b.c[2 * i], b1 = b.c[2 * i + 1];
        r.c[2 * i] = plus(r.c[2 * i], mod((u32)a0 * (u32)b0 + (u32)mul(a1, b1) * (u32)ZT.g[i]));
        r.c[2 * i + 1] = plus(r.c[2 * i + 1], mod((u32)a0 * (u32)b1 + (u32)a1 * (u32)b0));
    }
}
void add(Poly& r, const Poly& a) { for (int i = 0; i < N; ++i) r.c[i] = plus(r.c[i], a.c[i]); }

void encode(const Poly& f, int d, u8* out) {
    u32 acc = 0; int bits = 0;
    for (i16 c : f.c) { acc |= (u32)c << bits; bits += d; while (bits >= 8) { *out++ = (u8)acc; acc >>= 8; bits -= 8; } }
}
void decode(const u8* in, int d, Poly& f) {
    u32 acc = 0; int bits = 0;
    for (i16& c : f.c) { while (bits < d) { acc |= (u32)*in++ << bits; bits += 8; } c = (i16)(acc & ((1u << d) - 1)); acc >>= d; bits -= d; }
}
// Округление x * 2^d / Q и обратно.
void compress(Poly& f, int d) {
    for (i16& c : f.c) c = (i16)((((u64)(((u32)c << d) + Q / 2) * 1290168) >> 32) & ((1u << d) - 1));
}
void expand(Poly& f, int d) { for (i16& c : f.c) c = (i16)(((u32)c * Q + (1u << (d - 1))) >> d); }

void uniform(const u8 rho[32], u8 i, u8 j, Poly& f) {
    Keccak h(168);
    u8 t[3], ij[2] = { i, j };
    h.add(rho, 32).add(ij, 2); h.end(0x1F);
    for (int n = 0; n < N;) {
        h.get(t, 3);
        int a = t[0] | (t[1] & 15) << 8, b = t[1] >> 4 | t[2] << 4;
        if (a < Q) f.c[n++] = (i16)a;
        if (b < Q && n < N) f.c[n++] = (i16)b;
    }
}
void noise(const u8 s[32], u8 n, Poly& f) {
    Keccak h(136);
    u8 b[128];
    h.add(s, 32).add(&n, 1); h.end(0x1F); h.get(b, 128);
    for (int i = 0; i < N; ++i) {
        u8 v = (u8)(b[i / 2] >> (i % 2 * 4));
        f.c[i] = minus((i16)((v & 1) + (v >> 1 & 1)), (i16)((v >> 2 & 1) + (v >> 3 & 1)));
    }
    wipe(b, sizeof(b));
}

struct Work { Vec s, e, y, t; Poly a, r, v, m; u8 ct[CIPHER]; };

void encrypt(Work& w, const u8 pk[PUBLIC], const u8 m[32], const u8 coins[32], u8 ct[CIPHER]) {
    u8 n = 0;
    for (Poly& p : w.y.p) { noise(coins, n++, p); ntt(p); }
    w.v = Poly{};
    for (int i = 0; i < K; ++i) {
        w.r = Poly{};
        for (int j = 0; j < K; ++j) { uniform(pk + K * POLY, (u8)i, (u8)j, w.a); addMul(w.r, w.a, w.y.p[j]); }   // транспонированная
        unntt(w.r);
        noise(coins, n++, w.a);
        add(w.r, w.a);
        compress(w.r, DU);
        encode(w.r, DU, ct + i * 320);
        decode(pk + i * POLY, 12, w.a);
        addMul(w.v, w.a, w.y.p[i]);
    }
    unntt(w.v);
    noise(coins, n, w.a);
    add(w.v, w.a);
    decode(m, 1, w.m); expand(w.m, 1);
    add(w.v, w.m);
    compress(w.v, DV);
    encode(w.v, DV, ct + 960);
}
Work* work() { return static_cast<Work*>(memAlloc(sizeof(Work))); }
void done(Work* w) { wipe(w, sizeof(Work)); memFree(w); }
}

void sha3_256(const void* d, u64 n, u8 out[32]) { Keccak h(136); h.add(d, n); h.end(6); h.get(out, 32); }

void keypair(const u8 seed[64], u8 pk[PUBLIC], u8 sk[SECRET]) {
    Work* w = work();
    if (!w) return;
    u8 g[64], k = K, n = 0;
    sha3_512(seed, 32, &k, 1, g);
    for (Poly& p : w->s.p) { noise(g + 32, n++, p); ntt(p); }
    for (int i = 0; i < K; ++i) {
        noise(g + 32, n++, w->r); ntt(w->r);
        for (int j = 0; j < K; ++j) { uniform(g, (u8)j, (u8)i, w->a); addMul(w->r, w->a, w->s.p[j]); }
        encode(w->r, 12, pk + i * POLY);
        encode(w->s.p[i], 12, sk + i * POLY);
    }
    copy(pk + K * POLY, g, 32);
    copy(sk + K * POLY, pk, PUBLIC);
    sha3_256(pk, PUBLIC, sk + K * POLY + PUBLIC);
    copy(sk + SECRET - 32, seed + 32, 32);
    wipe(g, sizeof(g));
    done(w);
}
bool encapsulate(const u8 pk[PUBLIC], const u8 m[32], u8 ct[CIPHER], u8 key[SHARED]) {
    Work* w = work();
    if (!w) return false;
    bool ok = true;
    for (int i = 0; i < K; ++i) { decode(pk + i * POLY, 12, w->a); for (i16 c : w->a.c) ok &= c < Q; }
    u8 h[32], g[64];
    sha3_256(pk, PUBLIC, h);
    sha3_512(m, 32, h, 32, g);
    if (ok) encrypt(*w, pk, m, g + 32, ct);
    copy(key, g, 32);
    wipe(g, sizeof(g));
    done(w);
    return ok;
}
void decapsulate(const u8 sk[SECRET], const u8 ct[CIPHER], u8 key[SHARED]) {
    Work* w = work();
    if (!w) { randomBytes(key, SHARED); return; }
    const u8 *pk = sk + K * POLY, *h = pk + PUBLIC, *z = h + 32;
    w->r = Poly{};
    for (int i = 0; i < K; ++i) {
        decode(ct + i * 320, DU, w->a); expand(w->a, DU); ntt(w->a);
        decode(sk + i * POLY, 12, w->s.p[i]);
        addMul(w->r, w->s.p[i], w->a);
    }
    unntt(w->r);
    decode(ct + 960, DV, w->v); expand(w->v, DV);
    for (int i = 0; i < N; ++i) w->v.c[i] = minus(w->v.c[i], w->r.c[i]);
    compress(w->v, 1);
    u8 m[32], g[64], other[32];
    encode(w->v, 1, m);
    sha3_512(m, 32, h, 32, g);
    Keccak j(136);
    j.add(z, 32).add(ct, CIPHER); j.end(0x1F); j.get(other, 32);
    encrypt(*w, pk, m, g + 32, w->ct);
    // Подделанный шифртекст даёт случайный ключ, а не ошибку: по ошибке можно угадывать секрет.
    u8 pick = (u8)-(int)same(w->ct, ct, CIPHER);
    for (int i = 0; i < 32; ++i) key[i] = (u8)((g[i] & pick) | (other[i] & ~pick));
    wipe(m, 32); wipe(g, 64);
    done(w);
}
}
