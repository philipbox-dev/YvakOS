// ЫвакОС - подпись списка обновления: ECDSA P-256 поверх SHA-256, строка "sig <hex>" после end.
// Без зависимостей от ядра (tests/test_update_sign.cpp).
//
// Строки url и news дописывает сайт, поэтому под подпись они не попадают. Подменить ими
// систему нельзя: сумма каждого файла стоит в подписанной части.
#pragma once
#include "../types.h"
extern "C" {
#include "bearssl.h"
}

namespace yvak::update {
// Открытая половина ключа Ывак Inc. Закрытая есть только у того, кто выпускает образы.
inline constexpr u8 RELEASE_KEY[65] = {
    0x04, 0x2e, 0x88, 0x77, 0xaa, 0x4a, 0x3e, 0xc9, 0x12, 0x5a, 0xc4, 0x7c, 0xcc, 0x4a, 0x5d, 0x1c, 0xbb,
    0x1d, 0xc8, 0x63, 0x7a, 0x05, 0xd2, 0x7f, 0xcd, 0xbe, 0xaa, 0x51, 0x4a, 0xd0, 0x52, 0xa3, 0xf2,
    0x19, 0x4d, 0xc9, 0x24, 0xe5, 0x74, 0x15, 0xec, 0x2d, 0xb0, 0xd0, 0x47, 0x33, 0xdc, 0x7c, 0xce,
    0x88, 0x33, 0x9b, 0x08, 0xf8, 0x2e, 0x7b, 0xa8, 0x19, 0x75, 0x85, 0xd3, 0x01, 0x1b, 0x95, 0x08,
};

inline bool lineIs(const char* s, u64 n, const char* start) {
    u64 i = 0;
    for (; start[i]; ++i) if (i >= n || s[i] != start[i]) return false;
    return true;
}
inline int hexDigit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

inline bool signedBy(const char* text, u64 len, const u8 key[65]) {
    br_sha256_context h;
    br_sha256_init(&h);
    u64 at = 0;
    bool end = false;
    while (at < len && !end) {
        u64 n = 0;
        while (at + n < len && text[at + n] != '\n') ++n;
        if (at + n == len) return false;                    // последняя строка оборвана
        const char* l = text + at;
        if (!lineIs(l, n, "url ") && !lineIs(l, n, "news ")) br_sha256_update(&h, l, n + 1);
        end = n == 3 && lineIs(l, n, "end");
        at += n + 1;
    }
    if (!end || !lineIs(text + at, len - at, "sig ")) return false;
    u8 sig[80], sum[32];
    u64 k = 0;
    for (at += 4; at + 1 < len && text[at] != '\n'; at += 2) {
        int a = hexDigit(text[at]), b = hexDigit(text[at + 1]);
        if (a < 0 || b < 0 || k == sizeof(sig)) return false;
        sig[k++] = (u8)(a << 4 | b);
    }
    br_sha256_out(&h, sum);
    br_ec_public_key pk;
    pk.curve = BR_EC_secp256r1;
    pk.q = const_cast<u8*>(key);
    pk.qlen = 65;
    return br_ecdsa_i31_vrfy_asn1(&br_ec_p256_m31, sum, sizeof(sum), &pk, sig, k) == 1;
}
}
