// ЫвакОС - криптография MTProto. BearSSL даёт примитивы, а всё своё у Telegram
// (AES-IGE, разложение pq, RSA_PAD) здесь. TLS тут ни при чём: у протокола
// собственное шифрование поверх голого TCP.
#pragma once
#include "../types.h"

namespace yvak::tg {
struct Part { const void* p; u64 n; };

void sha1(u8 out[20], const Part* parts, int n);
void sha256(u8 out[32], const Part* parts, int n);
inline void sha1(u8 out[20], const void* p, u64 n) { Part x{ p, n }; sha1(out, &x, 1); }
inline void sha256(u8 out[32], const void* p, u64 n) { Part x{ p, n }; sha256(out, &x, 1); }

void pbkdf2Sha512(u8 out[64], const u8* pass, u32 passLen, const u8* salt, u32 saltLen, u32 iters);

// len кратен 16, in и out могут совпадать.
void aesIgeEncrypt(const u8 key[32], const u8 iv[32], const u8* in, u8* out, u64 len);
void aesIgeDecrypt(const u8 key[32], const u8 iv[32], const u8* in, u8* out, u64 len);

// Поток для обфускации транспорта: счётчик 128 бит, big endian.
struct AesCtr {
    u32 skey[120];
    u32 rounds;
    u8 iv[16], stream[16];
    int used;
    void init(const u8 key[32], const u8 ivIn[16]);
    void run(u8* d, u64 n);
};

// Большие числа: байты big endian длиной ровно modLen.
bool modPow(u8* out, const u8* base, u32 baseLen, const u8* exp, u32 expLen, const u8* mod, u32 modLen);
void modMul(u8* out, const u8* a, const u8* b, const u8* mod, u32 n);
void modAdd(u8* out, const u8* a, const u8* b, const u8* mod, u32 n);
void modSub(u8* out, const u8* a, const u8* b, const u8* mod, u32 n);
int  bigCmp(const u8* a, const u8* b, u32 n);

// pq меньше 2^64: Telegram всегда шлёт произведение двух 32-битных простых.
bool factorPq(u64 pq, u32& p, u32& q);

#ifdef TG_TEST_DC
constexpr u64 RSA_FINGERPRINT = 0xb25898df208d2603ull;
#else
constexpr u64 RSA_FINGERPRINT = 0xd09d1d85de64fd85ull;
#endif
extern const u8 DH_PRIME[256];
// data до 144 байт. out - 256 байт для req_DH_params.
bool rsaPad(u8 out[256], const u8* data, u32 n);
}
