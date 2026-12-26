// ЫвакОС - вход с облачным паролем. Сам пароль на сервер не уходит: обе стороны
// доказывают, что знают его, по схеме SRP, формулы из core.telegram.org/api/srp.
#include "client_internal.hpp"
#include "crypto.hpp"
#include "io.hpp"
#include "../lib/string.h"

namespace yvak::tg {
namespace {
constexpr u32 N = 256, ITERS = 100000, SALT_MAX = 128;
struct Params {
    bool ok;
    u8 salt1[SALT_MAX], salt2[SALT_MAX], p[N], gB[N], g[N];
    u32 n1, n2;
    i64 srpId;
};
Params g_srp;

void leftPad(u8* out, const u8* in, u32 n) { memset(out, 0, N); memcpy(out + N - n, in, n); }

void saltHash(u8 out[32], const u8* d, u32 n, const u8* salt, u32 sn) {
    Part p[3] = { { salt, sn }, { d, n }, { salt, sn } };
    sha256(out, p, 3);
}

void passHash(u8 out[32], const char* pass) {
    const Params& s = g_srp;
    u8 a[32], b[32], big[64];
    saltHash(a, (const u8*)pass, (u32)strlen(pass), s.salt1, s.n1);
    saltHash(b, a, 32, s.salt2, s.n2);
    pbkdf2Sha512(big, b, 32, s.salt1, s.n1, ITERS);
    saltHash(out, big, 64, s.salt2, s.n2);
}
}

void srpRemember(const Obj* o) {
    Params& s = g_srp;
    s.ok = false;
    const Obj* a = o->obj("current_algo");
    Bytes b = o->bytes("srp_B");
    if (!a || a->id != C_passwordKdfAlgoSHA256SHA256PBKDF2HMACSHA512iter100000SHA256ModPow || !b.n || b.n > N) return;
    Bytes s1 = a->bytes("salt1"), s2 = a->bytes("salt2"), p = a->bytes("p");
    if (s1.n > SALT_MAX || s2.n > SALT_MAX || p.n != N) return;
    memcpy(s.salt1, s1.p, s1.n); s.n1 = s1.n;
    memcpy(s.salt2, s2.p, s2.n); s.n2 = s2.n;
    memcpy(s.p, p.p, N);
    leftPad(s.gB, b.p, b.n);
    memset(s.g, 0, N);
    s.g[N - 1] = (u8)a->num("g");
    s.srpId = o->num("srp_id");
    // Простое тут тоже должно быть то самое, иначе сервер мог бы подсунуть слабое.
    s.ok = !memcmp(s.p, DH_PRIME, N);
}

bool srpAnswer(const char* pass, Out& out) {
    const Params& s = g_srp;
    if (!s.ok) return false;
    u8 x32[32], x[N], a[N], gA[N], k[32], kBig[N], u32b[32], uBig[N], v[N], kv[N], t[N], exp[N], sA[N], kA[32];
    u8 gOne = s.g[N - 1];
    passHash(x32, pass);
    leftPad(x, x32, 32);
    io::random(a, N);
    if (a[0] >= DH_PRIME[0]) a[0] = (u8)(DH_PRIME[0] - 1);
    if (!modPow(gA, &gOne, 1, a, N, s.p, N)) return false;
    Part pk[2] = { { s.p, N }, { s.g, N } };
    sha256(k, pk, 2);
    leftPad(kBig, k, 32);
    Part pu[2] = { { gA, N }, { s.gB, N } };
    sha256(u32b, pu, 2);
    leftPad(uBig, u32b, 32);
    if (!modPow(v, &gOne, 1, x32, 32, s.p, N)) return false;
    modMul(kv, kBig, v, s.p, N);
    modSub(t, s.gB, kv, s.p, N);
    // Показатель степени считаем по модулю p-1: у простого p это законно и не
    // требует длинных чисел вдвое больше модуля.
    u8 phi[N];
    memcpy(phi, s.p, N);
    phi[N - 1] -= 1;
    modMul(exp, uBig, x, phi, N);
    modAdd(exp, exp, a, phi, N);
    if (!modPow(sA, t, N, exp, N, s.p, N)) return false;
    sha256(kA, sA, N);

    u8 hp[32], hg[32], h1[32], h2[32], m1[32];
    sha256(hp, s.p, N);
    sha256(hg, s.g, N);
    for (int i = 0; i < 32; ++i) hp[i] ^= hg[i];
    sha256(h1, s.salt1, s.n1);
    sha256(h2, s.salt2, s.n2);
    Part pm[6] = { { hp, 32 }, { h1, 32 }, { h2, 32 }, { gA, N }, { s.gB, N }, { kA, 32 } };
    sha256(m1, pm, 6);
    out.u32le(F_auth_checkPassword).u32le(C_inputCheckPasswordSRP).i64le(s.srpId).bytes(gA, N).bytes(m1, 32);
    return out.ok();
}
}
