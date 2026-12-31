// ЫвакОС - ML-KEM-768 (FIPS 203): обмен ключами, который не вскроет и квантовый компьютер.
// В SSH идёт вместе с X25519: сломать надо оба.
#pragma once
#include "bytes.hpp"

namespace yvak::net::ssh::mlkem {
constexpr int PUBLIC = 1184, SECRET = 2400, CIPHER = 1088, SHARED = 32;

void sha3_256(const void* d, u64 n, u8 out[32]);
// seed - 64 случайных байта (d и z).
void keypair(const u8 seed[64], u8 pk[PUBLIC], u8 sk[SECRET]);
// m - 32 случайных байта. false - открытый ключ испорчен.
bool encapsulate(const u8 pk[PUBLIC], const u8 m[32], u8 ct[CIPHER], u8 key[SHARED]);
void decapsulate(const u8 sk[SECRET], const u8 ct[CIPHER], u8 key[SHARED]);
}
