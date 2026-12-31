// ЫвакОС - протокол Ывак Connect: рукопожатие и шифрованные записи поверх TCP.
// Описание для второй стороны в docs/connect.md. Без зависимостей от ядра (tests/test_link.cpp).
//
//   телефон   "YVC1" вид id[16] ключ[65] случайное[16]                              102 байта
//   компьютер "YVC1" ответ ключ[65] случайное[16] HMAC(PSK, "srv" + всё до него)    118 байт
//   телефон   HMAC(PSK, "cli" + обе посылки)                                         32 байта
//
// PSK - 32 байта, общие с привязки (или одноразовые из QR). Ключи сеанса зависят ещё и от ECDH на
// P-256, поэтому украденный позже PSK не открывает записанные раньше разговоры.
#pragma once
#include "../types.h"
extern "C" {
#include "bearssl.h"
}

namespace yvak::link {
constexpr u16 PORT = 8470;
constexpr int ID = 16, KEY = 32, POINT = 65, MAC = 32, TAG = 16;
constexpr int HELLO = 4 + 1 + ID + POINT + 16, ANSWER = 4 + 1 + POINT + 16 + MAC;
constexpr u32 MAX_BODY = 1u << 20;
enum Kind : u8 { K_PAIR, K_KNOWN };
enum Reply : u8 { R_OK, R_UNKNOWN };

enum Msg : u8 {
    M_INFO = 1, M_PING, M_PAIRED, M_STATUS,
    M_MOVE = 10, M_BUTTON, M_WHEEL, M_POINT, M_KEY, M_TEXT,
    M_SCREEN_ON = 20, M_SCREEN_OFF, M_VIDEO_HEAD, M_VIDEO, M_SOUND_ON, M_SOUND_OFF, M_SOUND,
    M_PSOUND_ON = 30, M_PSOUND_OFF, M_PSOUND, M_PSCREEN_ON, M_PSCREEN_OFF, M_PVIDEO,
    M_APPS = 40, M_LAUNCH, M_CLIP, M_VOLUME, M_POWER, M_NOTE,
    M_FILE = 50, M_DATA, M_END, M_RESULT, M_LIST, M_GET,
    M_CAMS = 60, M_CAM_ON, M_CAM_OFF, M_CAM, M_MIC_ON, M_MIC_OFF, M_MIC,
};

inline void put16(u8* p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
inline void put32(u8* p, u32 v) { put16(p, v); put16(p + 2, v >> 16); }
inline void put64(u8* p, u64 v) { put32(p, (u32)v); put32(p + 4, (u32)(v >> 32)); }
inline u32 get16(const u8* p) { return (u32)(p[0] | p[1] << 8); }
inline u32 get32(const u8* p) { return get16(p) | get16(p + 2) << 16; }
inline u64 get64(const u8* p) { return get32(p) | (u64)get32(p + 4) << 32; }
inline void copy(void* d, const void* s, u64 n) { __builtin_memcpy(d, s, n); }
inline bool same(const u8* a, const u8* b, int n) { u8 x = 0; for (int i = 0; i < n; ++i) x |= a[i] ^ b[i]; return !x; }

struct Part { const void* p; u64 n; };
inline void hmac(const u8* key, u64 keyLen, const Part* parts, int n, u8 out[32]) {
    br_hmac_key_context kc;
    br_hmac_context h;
    br_hmac_key_init(&kc, &br_sha256_vtable, key, keyLen);
    br_hmac_init(&h, &kc, 0);
    for (int i = 0; i < n; ++i) br_hmac_update(&h, parts[i].p, parts[i].n);
    br_hmac_out(&h, out);
}

struct Keys { u8 toServer[KEY] = {}, toClient[KEY] = {}; };
inline void derive(const u8 psk[KEY], const u8 shared[32], const u8 hello[HELLO], const u8 answer[ANSWER], Keys& k) {
    Part all[] = { { "key", 3 }, { shared, 32 }, { hello, (u64)HELLO }, { answer, (u64)ANSWER } };
    u8 prk[32];
    hmac(psk, KEY, all, 4, prk);
    Part a{ "c2s", 3 }, b{ "s2c", 3 };
    hmac(prk, 32, &a, 1, k.toServer);
    hmac(prk, 32, &b, 1, k.toClient);
}

// Ключевая пара и общий секрет: X произведения. secret - 32 случайных байта.
inline bool publicKey(const u8 secret[32], u8 out[POINT]) { return br_ec_p256_m31.mulgen(out, secret, 32, BR_EC_secp256r1) == (size_t)POINT; }
inline bool sharedKey(const u8 secret[32], const u8 peer[POINT], u8 out[32]) {
    u8 t[POINT];
    copy(t, peer, POINT);
    if (peer[0] != 4 || !br_ec_p256_m31.mul(t, POINT, secret, 32, BR_EC_secp256r1)) return false;
    copy(out, t + 1, 32);
    return true;
}

// Сторона компьютера. random - 48 байт: ключ и случайное.
inline bool answer(const u8 hello[HELLO], const u8 psk[KEY], const u8 random[48], u8 out[ANSWER], u8 wantMac[MAC], Keys& k) {
    copy(out, "YVC1", 4);
    out[4] = R_OK;
    u8 shared[32];
    if (!publicKey(random, out + 5) || !sharedKey(random, hello + 21, shared)) return false;
    copy(out + 5 + POINT, random + 32, 16);
    Part s[] = { { "srv", 3 }, { hello, (u64)HELLO }, { out, (u64)(ANSWER - MAC) } };
    hmac(psk, KEY, s, 3, out + ANSWER - MAC);
    Part c[] = { { "cli", 3 }, { hello, (u64)HELLO }, { out, (u64)ANSWER } };
    hmac(psk, KEY, c, 3, wantMac);
    derive(psk, shared, hello, out, k);
    return true;
}

// Запись: длина 4 байта, шифр, метка. Номер записи и есть nonce, повторить старую нельзя.
struct Cipher {
    u8 key[KEY] = {};
    u64 n = 0;
    void nonce(u8 out[12]) { put32(out, 0); put64(out + 4, n++); }
    // buf: 4 байта, тело len, место под метку. Возвращает полную длину.
    u32 seal(u8* buf, u32 len) {
        u8 iv[12];
        nonce(iv);
        put32(buf, len);
        br_poly1305_ctmul_run(key, iv, buf + 4, len, buf, 4, buf + 4 + len, br_chacha20_ct_run, 1);
        return len + 4 + TAG;
    }
    // head - длина, body - шифр и метка за ним.
    bool open(const u8 head[4], u8* body, u32 len) {
        u8 iv[12], tag[TAG];
        nonce(iv);
        br_poly1305_ctmul_run(key, iv, body, len, head, 4, tag, br_chacha20_ct_run, 0);
        return same(tag, body + len, TAG);
    }
};

// Поиск: телефон шлёт "YVC?" всем, компьютер отвечает "YVC!" id[16] порт[2] имя.
inline bool isProbe(const u8* d, int n) { return n >= 4 && !__builtin_memcmp(d, "YVC?", 4); }

inline void hexOf(const u8* p, int n, char* out) {
    static constexpr char H[] = "0123456789abcdef";
    for (int i = 0; i < n; ++i) { out[i * 2] = H[p[i] >> 4]; out[i * 2 + 1] = H[p[i] & 15]; }
    out[n * 2] = 0;
}
inline bool unhex(const char* s, int n, u8* out) {
    for (int i = 0; i < n * 2; ++i) {
        char c = s[i];
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return false;
        out[i / 2] = (u8)(i & 1 ? out[i / 2] | v : v << 4);
    }
    return true;
}
}
