// ЫвакОС - записи хранилища паролей: разбор, запись, ввоз из CSV, коды TOTP, новые пароли.
// Без зависимостей от ядра (tests/test_sealed.cpp).
#pragma once
#include "../types.h"
extern "C" {
#include "bearssl.h"
}

namespace yvak::desk::vault {
constexpr int MAX = 1000, FIELDS = 6;
struct Entry {
    char title[96] = {}, site[160] = {}, login[128] = {}, pass[160] = {}, totp[96] = {}, note[512] = {};
};
struct Field { char* p; int cap; };
inline Field field(Entry& e, int i) {
    Field f[FIELDS] = { { e.title, 96 }, { e.site, 160 }, { e.login, 128 }, { e.pass, 160 }, { e.totp, 96 }, { e.note, 512 } };
    return f[i];
}

// Обрезать по границе буквы, а не посреди неё.
inline void put(Field f, const char* s, int n) {
    if (n > f.cap - 1) { n = f.cap - 1; while (n && ((u8)s[n] & 0xC0) == 0x80) --n; }
    for (int i = 0; i < n; ++i) f.p[i] = s[i];
    f.p[n] = 0;
}

// Поля через 0x1F, записи через 0x1E: в тексте таких знаков не бывает.
inline int parse(const char* s, u64 len, Entry* out, int max) {
    int n = 0;
    for (u64 i = 0; i < len && n < max;) {
        Entry& e = out[n] = Entry();
        for (int k = 0; i < len; ++k) {
            u64 a = i;
            while (i < len && s[i] != 0x1F && s[i] != 0x1E) ++i;
            if (k < FIELDS) put(field(e, k), s + a, (int)(i - a));
            if (i == len || s[i++] == 0x1E) break;
        }
        ++n;
    }
    return n;
}
inline u64 render(Entry* e, int n, char* out) {              // out: sizeof(Entry) * n хватает всегда
    u64 k = 0;
    for (int i = 0; i < n; ++i)
        for (int f = 0; f < FIELDS; ++f) {
            for (const char* p = field(e[i], f).p; *p; ++p) if (*p != 0x1E && *p != 0x1F) out[k++] = *p;
            out[k++] = f == FIELDS - 1 ? 0x1E : 0x1F;
        }
    return k;
}

inline bool sameWord(const char* s, int n, const char* w) {
    int i = 0;
    for (; i < n && w[i]; ++i) if ((s[i] >= 'A' && s[i] <= 'Z' ? s[i] + 32 : s[i]) != w[i]) return false;
    return i == n && !w[i];
}

// CSV из браузеров и других хранилищ: колонки узнаются по первой строке. -1 - не похоже.
inline int fromCsv(const char* s, u64 len, Entry* out, int max) {
    u64 at = len >= 3 && (u8)s[0] == 0xEF ? 3 : 0;
    char cell[600];
    int n = 0;
    auto next = [&](bool& last) {                            // одна ячейка, кавычки по RFC 4180
        n = 0;
        bool q = at < len && s[at] == '"';
        if (q) ++at;
        for (; at < len; ++at) {
            char c = s[at];
            if (q && c == '"') { if (at + 1 < len && s[at + 1] == '"') ++at; else { q = false; continue; } }
            else if (!q && (c == ',' || c == '\n' || c == '\r')) break;
            if (n < (int)sizeof(cell)) cell[n++] = c;
        }
        last = at >= len || s[at] != ',';
        while (last && at < len && s[at] == '\r') ++at;
        if (at < len) ++at;
    };
    int map[32], cols = 0;
    bool last = false, pass = false;
    while (!last && cols < 32) {
        next(last);
        int f = -1;
        if (sameWord(cell, n, "name") || sameWord(cell, n, "title")) f = 0;
        else if (sameWord(cell, n, "url") || sameWord(cell, n, "login_uri") || sameWord(cell, n, "website")) f = 1;
        else if (sameWord(cell, n, "username") || sameWord(cell, n, "login_username") || sameWord(cell, n, "login")) f = 2;
        else if (sameWord(cell, n, "password") || sameWord(cell, n, "login_password")) { f = 3; pass = true; }
        else if (sameWord(cell, n, "totp") || sameWord(cell, n, "login_totp") || sameWord(cell, n, "otpauth")) f = 4;
        else if (sameWord(cell, n, "note") || sameWord(cell, n, "notes")) f = 5;
        map[cols++] = f;
    }
    if (!pass || !last) return -1;
    int count = 0;
    while (at < len && count < max) {
        Entry& e = out[count] = Entry();
        last = false;
        for (int c = 0; !last; ++c) { next(last); if (c < cols && map[c] >= 0) put(field(e, map[c]), cell, n); }
        if (!e.title[0]) {                                   // Firefox имён не пишет: берём адрес сайта
            const char* p = e.site;
            for (const char* q = p; *q; ++q) if (q[0] == '/' && q[1] == '/') { p = q + 2; break; }
            int k = 0;
            while (p[k] && p[k] != '/') ++k;
            put(field(e, 0), p, k);
        }
        if (e.pass[0] || e.login[0]) ++count;
    }
    return count;
}

// Секрет TOTP: base32 или ссылка otpauth://...secret=... Возвращает 6 цифр, -1 - секрет непонятен.
inline int totp(const char* secret, u64 unixTime) {
    const char* s = secret;
    for (const char* p = s; *p; ++p) {
        const char* w = "secret=";
        int i = 0;
        while (w[i] && p[i] == w[i]) ++i;
        if (!w[i]) { s = p + 7; break; }
    }
    u8 key[64];
    int n = 0, bits = 0;
    u32 acc = 0;
    for (; *s && *s != '&' && *s != '='; ++s) {
        char c = *s >= 'a' && *s <= 'z' ? (char)(*s - 32) : *s;
        if (c == ' ' || c == '-') continue;
        int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= '2' && c <= '7' ? c - '2' + 26 : -1;
        if (v < 0 || n == (int)sizeof(key)) return -1;
        acc = acc << 5 | (u32)v; bits += 5;
        if (bits >= 8) { bits -= 8; key[n++] = (u8)(acc >> bits); }
    }
    if (n < 5) return -1;
    u64 step = unixTime / 30;
    u8 msg[8], h[20];
    for (int i = 0; i < 8; ++i) msg[i] = (u8)(step >> (56 - i * 8));
    br_hmac_key_context kc;
    br_hmac_context hc;
    br_hmac_key_init(&kc, &br_sha1_vtable, key, (size_t)n);
    br_hmac_init(&hc, &kc, 0);
    br_hmac_update(&hc, msg, 8);
    br_hmac_out(&hc, h);
    int o = h[19] & 15;
    return (int)(((u32)(h[o] & 127) << 24 | (u32)h[o + 1] << 16 | (u32)h[o + 2] << 8 | h[o + 3]) % 1000000);
}

// Новый пароль: len знаков, обязательно строчная, прописная и цифра. random - любое число байт.
inline void generate(char* out, int len, bool signs, void (*random)(void*, int)) {
    static constexpr char ABC[] = "abcdefghijkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789!#%+-=?@_";
    const int all = signs ? 65 : 56;                         // без похожих l, o, I, O, 0, 1
    for (;;) {
        bool lo = false, up = false, dig = false, sign = !signs;
        for (int i = 0; i < len;) {
            u8 b;
            random(&b, 1);
            if (b >= 256 / all * all) continue;              // иначе первые буквы выпадали бы чаще
            char c = out[i++] = ABC[b % all];
            lo |= c >= 'a' && c <= 'z'; up |= c >= 'A' && c <= 'Z'; dig |= c >= '0' && c <= '9';
            sign |= !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'));
        }
        out[len] = 0;
        if (lo && up && dig && sign) return;
    }
}
}
