// ЫвакОС - WPA2-PSK: PBKDF2, PRF, MIC, AES Key Unwrap, рукопожатие EAPOL-Key.

#include "wpa.hpp"
#include "../lib/string.h"
#include <bearssl.h>

namespace yvak::net::wpa {
namespace {
void hmacSha1(const u8* key, int klen, const u8* d1, int l1, const u8* d2, int l2, u8 out[20]) {
    br_hmac_key_context kc;
    br_hmac_key_init(&kc, &br_sha1_vtable, key, (size_t)klen);
    br_hmac_context c;
    br_hmac_init(&c, &kc, 0);
    if (l1) br_hmac_update(&c, d1, (size_t)l1);
    if (l2) br_hmac_update(&c, d2, (size_t)l2);
    br_hmac_out(&c, out);
}

u16 rd16(const u8* p) { return (u16)((p[0] << 8) | p[1]); }
void wr16(u8* p, u16 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }
u64 rd64(const u8* p) { u64 v = 0; for (int i = 0; i < 8; ++i) v = (v << 8) | p[i]; return v; }
void wr64(u8* p, u64 v) { for (int i = 7; i >= 0; --i) { p[i] = (u8)v; v >>= 8; } }
int cmp(const u8* a, const u8* b, int n) { for (int i = 0; i < n; ++i) if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1; return 0; }
void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

constexpr int O_TYPE = 1, O_DESC = 4, O_INFO = 5, O_KLEN = 7, O_REPLAY = 9, O_NONCE = 17, O_IV = 49,
              O_RSC = 65, O_MIC = 81, O_DLEN = 97, O_DATA = 99;

constexpr u16 KI_VER_MASK = 7, KI_PAIRWISE = 1 << 3, KI_INSTALL = 1 << 6, KI_ACK = 1 << 7, KI_MIC = 1 << 8,
              KI_SECURE = 1 << 9, KI_ERROR = 1 << 10, KI_REQUEST = 1 << 11, KI_ENCDATA = 1 << 12;

int buildKey(Handshake& h, u8* out, int cap, u16 info, const u8* nonce, const u8* data, int dlen) {
    int len = O_DATA + dlen;
    if (len > cap) return -1;
    memset(out, 0, (usize)len);
    out[0] = 2;
    out[O_TYPE] = 3;
    wr16(out + 2, (u16)(len - 4));
    out[O_DESC] = 2;
    wr16(out + O_INFO, info);
    wr16(out + O_KLEN, 0);
    wr64(out + O_REPLAY, h.replay);
    if (nonce) memcpy(out + O_NONCE, nonce, 32);
    wr16(out + O_DLEN, (u16)dlen);
    if (dlen) memcpy(out + O_DATA, data, (usize)dlen);
    micSha1(h.ptk, out, len, out + O_MIC);
    return len;
}

bool checkMic(Handshake& h, const u8* f, int len) {
    u8 tmp[1024];
    if (len > (int)sizeof(tmp)) return false;
    memcpy(tmp, f, (usize)len);
    memset(tmp + O_MIC, 0, 16);
    u8 mic[16];
    micSha1(h.ptk, tmp, len, mic);
    return !cmp(mic, f + O_MIC, 16);
}

bool findGtk(Handshake& h, const u8* d, int n) {
    for (int i = 0; i + 2 <= n;) {
        u8 t = d[i], l = d[i + 1];
        if (t == 0xDD && l == 0 ) break;
        if (i + 2 + l > n) break;
        if (t == 0xDD && l >= 6 && d[i + 2] == 0x00 && d[i + 3] == 0x0F && d[i + 4] == 0xAC && d[i + 5] == 0x01) {
            int glen = l - 6;
            if (glen < 16 || glen > 32) return false;
            h.gtkIdx = d[i + 6] & 3;
            memcpy(h.gtk, d + i + 8, (usize)glen);
            h.gtkLen = glen;
            return true;
        }
        i += 2 + l;
    }
    return false;
}
}

void pmk(const char* pass, const u8* ssid, int ssidLen, u8 out[32]) {
    int plen = (int)strlen(pass);
    for (int blk = 1; blk <= 2; ++blk) {
        u8 salt[40];
        memcpy(salt, ssid, (usize)ssidLen);
        salt[ssidLen] = 0; salt[ssidLen + 1] = 0; salt[ssidLen + 2] = 0; salt[ssidLen + 3] = (u8)blk;
        u8 u[20], t[20];
        hmacSha1(reinterpret_cast<const u8*>(pass), plen, salt, ssidLen + 4, nullptr, 0, u);
        memcpy(t, u, 20);
        for (int it = 1; it < 4096; ++it) {
            hmacSha1(reinterpret_cast<const u8*>(pass), plen, u, 20, nullptr, 0, u);
            for (int k = 0; k < 20; ++k) t[k] ^= u[k];
        }
        memcpy(out + (blk - 1) * 20, t, blk == 1 ? 20 : 12);
    }
}

void prf(const u8* key, int klen, const char* label, const u8* data, int dlen, u8* out, int outLen) {
    u8 buf[256];
    int ll = (int)strlen(label);
    if (ll + 1 + dlen + 1 > (int)sizeof(buf)) return;
    memcpy(buf, label, (usize)ll);
    buf[ll] = 0;
    memcpy(buf + ll + 1, data, (usize)dlen);
    int n = ll + 1 + dlen + 1;
    for (int i = 0, pos = 0; pos < outLen; ++i) {
        buf[n - 1] = (u8)i;
        u8 h[20];
        hmacSha1(key, klen, buf, n, nullptr, 0, h);
        int c = outLen - pos < 20 ? outLen - pos : 20;
        memcpy(out + pos, h, (usize)c);
        pos += c;
    }
}

bool aesUnwrap(const u8* kek, int kekLen, const u8* in, int inLen, u8* out) {
    if (inLen < 24 || inLen % 8) return false;
    int n = inLen / 8 - 1;
    u8 a[8];
    memcpy(a, in, 8);
    memcpy(out, in + 8, (usize)(n * 8));
    br_aes_ct_cbcdec_keys k;
    br_aes_ct_cbcdec_init(&k, kek, (size_t)kekLen);
    for (int j = 5; j >= 0; --j) {
        for (int i = n; i >= 1; --i) {
            u64 t = (u64)(n * j + i);
            u8 b[16];
            u64 av = rd64(a) ^ t;
            wr64(b, av);
            memcpy(b + 8, out + (i - 1) * 8, 8);
            u8 iv[16] = {};
            br_aes_ct_cbcdec_run(&k, iv, b, 16);
            memcpy(a, b, 8);
            memcpy(out + (i - 1) * 8, b + 8, 8);
        }
    }
    for (int i = 0; i < 8; ++i) if (a[i] != 0xA6) return false;
    return true;
}

void micSha1(const u8 kck[16], const u8* data, int len, u8 mic[16]) {
    u8 h[20];
    hmacSha1(kck, 16, data, len, nullptr, 0, h);
    memcpy(mic, h, 16);
}

int rsnIe(u8* o, u8 group) {
    static const u8 tmpl[] = {
        0x30, 0x14, 0x01, 0x00,
        0x00, 0x0F, 0xAC, 0x04,
        0x01, 0x00, 0x00, 0x0F, 0xAC, 0x04,
        0x01, 0x00, 0x00, 0x0F, 0xAC, 0x02,
        0x00, 0x00,
    };
    memcpy(o, tmpl, sizeof(tmpl));
    o[7] = group;
    return (int)sizeof(tmpl);
}

void start(Handshake& h, const u8 p[32], const u8 aa[6], const u8 spa[6], const u8 snonce[32], u8 group) {
    h = Handshake{};
    memcpy(h.pmk, p, 32);
    memcpy(h.aa, aa, 6);
    memcpy(h.spa, spa, 6);
    memcpy(h.snonce, snonce, 32);
    h.ieLen = rsnIe(h.ie, group);
    h.state = S_WAIT_M1;
}

int onEapol(Handshake& h, const u8* f, int len, u8* out, int cap) {
    if (len < O_DATA || f[O_TYPE] != 3) return 0;
    int body = rd16(f + 2) + 4;
    if (body > len) { scopy(h.err, "обрезанный кадр EAPOL", sizeof(h.err)); return -1; }
    len = body;
    if (f[O_DESC] != 2) { scopy(h.err, "не RSN (WPA1 не поддерживается)", sizeof(h.err)); return -1; }
    u16 info = rd16(f + O_INFO);
    int ver = info & KI_VER_MASK;
    if (ver != 2) { scopy(h.err, "версия ключа не HMAC-SHA1/AES", sizeof(h.err)); return -1; }
    u64 replay = rd64(f + O_REPLAY);
    if (h.replaySet && replay <= h.replay && (info & KI_MIC)) { scopy(h.err, "повтор кадра (replay)", sizeof(h.err)); return 0; }
    int dlen = rd16(f + O_DLEN);
    if (O_DATA + dlen > len) { scopy(h.err, "длина данных ключа", sizeof(h.err)); return -1; }

    if ((info & KI_PAIRWISE) && (info & KI_ACK) && !(info & KI_MIC)) {
        memcpy(h.anonce, f + O_NONCE, 32);
        u8 d[76];
        bool aFirst = cmp(h.aa, h.spa, 6) < 0;
        memcpy(d, aFirst ? h.aa : h.spa, 6);
        memcpy(d + 6, aFirst ? h.spa : h.aa, 6);
        bool nFirst = cmp(h.anonce, h.snonce, 32) < 0;
        memcpy(d + 12, nFirst ? h.anonce : h.snonce, 32);
        memcpy(d + 44, nFirst ? h.snonce : h.anonce, 32);
        prf(h.pmk, 32, "Pairwise key expansion", d, 76, h.ptk, 48);
        h.havePtk = true;
        h.replay = replay; h.replaySet = true;
        h.state = S_WAIT_M3;
        return buildKey(h, out, cap, (u16)(2 | KI_PAIRWISE | KI_MIC), h.snonce, h.ie, h.ieLen);
    }
    if (!h.havePtk) { scopy(h.err, "ключ до сообщения 1", sizeof(h.err)); return -1; }
    if (!checkMic(h, f, len)) { scopy(h.err, "MIC не сошёлся - неверный пароль?", sizeof(h.err)); h.state = S_FAILED; return -1; }
    h.replay = replay; h.replaySet = true;

    u8 plain[256];
    int plen = 0;
    if ((info & KI_ENCDATA) && dlen) {
        if (dlen > (int)sizeof(plain) + 8 || !aesUnwrap(h.ptk + 16, 16, f + O_DATA, dlen, plain)) {
            scopy(h.err, "не расшифровались данные ключа", sizeof(h.err));
            return -1;
        }
        plen = dlen - 8;
    }

    if (info & KI_PAIRWISE) {
        if (cmp(h.anonce, f + O_NONCE, 32)) { scopy(h.err, "ANonce сменился", sizeof(h.err)); return -1; }
        if (plen) findGtk(h, plain, plen);
        h.installPtk = (info & KI_INSTALL) != 0;
        h.installGtk = h.gtkLen > 0;
        h.state = S_DONE;
        return buildKey(h, out, cap, (u16)(2 | KI_PAIRWISE | KI_MIC | KI_SECURE), nullptr, nullptr, 0);
    }

    if (plen && findGtk(h, plain, plen)) h.installGtk = true;
    return buildKey(h, out, cap, (u16)(2 | KI_MIC | KI_SECURE), nullptr, nullptr, 0);
}
}
