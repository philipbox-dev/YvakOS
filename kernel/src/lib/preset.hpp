// ЫвакОС - предустановка: файл ustanovka.txt в корне раздела данных. Его пишет прошивальщик или
// администратор руками, система читает один раз, пока в ней нет ни одного пользователя.
// Описание в docs/ustanovka.md. Без зависимостей от ядра (tests/test_preset.cpp).
#pragma once
#include "passhash.hpp"

namespace yvak::preset {
constexpr const char* FILE_NAME = "ustanovka.txt";
constexpr const char* MAGIC = "YVAK-SETUP 1";
constexpr int TEXT_MAX = 4096, NO_TZ = 9999;

struct Preset {
    char name[64] = "", login[32] = "";
    char pass[passhash::CAP] = "";                         // готовая сумма
    char password[64] = "";                                // открытый пароль, если файл писали руками
    char lang[3] = "";                                     // ru, en
    char ssid[33] = "", key[64] = "";
    char off[160] = "";                                    // что выключить, через запятую
    int tz = NO_TZ;                                        // минуты от Гринвича
};

struct Field { const char* key; int at, cap; };
inline constexpr Field FIELDS[] = {
    { "name", __builtin_offsetof(Preset, name), 64 }, { "login", __builtin_offsetof(Preset, login), 32 },
    { "pass", __builtin_offsetof(Preset, pass), passhash::CAP }, { "password", __builtin_offsetof(Preset, password), 64 },
    { "lang", __builtin_offsetof(Preset, lang), 3 }, { "wifi", __builtin_offsetof(Preset, ssid), 33 },
    { "wifikey", __builtin_offsetof(Preset, key), 64 }, { "off", __builtin_offsetof(Preset, off), 160 },
};

inline bool is(const char* s, u64 n, const char* w) { u64 i = 0; for (; w[i]; ++i) if (i >= n || s[i] != w[i]) return false; return i == n; }
inline bool same(const char* a, const char* b) { return is(a, passhash::length(a), b); }

// Идентификаторы программ через запятую: строчные латинские, цифры, дефис.
inline bool listOk(const char* s) { for (; *s; ++s) if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '-' || *s == ',')) return false; return true; }
inline bool listed(const char* list, const char* id) {
    while (*list) {
        u64 n = 0;
        while (list[n] && list[n] != ',') ++n;
        if (is(list, n, id)) return true;
        list += n + (list[n] == ',');
    }
    return false;
}

// Из логина получается имя папки и строка /etc/passwd.
inline bool loginOk(const char* s) {
    if (*s == '.' || same(s, "linux")) return false;       // /home/linux занят слоем Linux
    for (; *s; ++s) if (*s == '/' || *s == ':' || *s == ' ') return false;
    return true;
}

inline bool sound(const Preset& p) {
    if (!loginOk(p.login)) return false;
    if (p.pass[0] && !passhash::valid(p.pass)) return false;
    if (p.lang[0] && !same(p.lang, "ru") && !same(p.lang, "en")) return false;
    if (p.key[0] && (passhash::length(p.key) < 8 || !p.ssid[0])) return false;
    if (p.tz != NO_TZ && (p.tz < -720 || p.tz > 840)) return false;
    return listOk(p.off);
}

// Незнакомый ключ, лишняя длина или управляющий знак - ошибка: молча пропущенная строка
// "off" хуже, чем не принятый файл. bad - номер строки с ошибкой.
inline bool parse(const char* s, u64 n, Preset& p, int& bad) {
    p = Preset{};
    bad = 0;
    if (n >= 3 && (u8)s[0] == 0xEF && (u8)s[1] == 0xBB && (u8)s[2] == 0xBF) { s += 3; n -= 3; }     // метка Блокнота
    if (n > (u64)TEXT_MAX) return false;
    bool first = true;
    for (u64 at = 0; at < n;) {
        u64 len = 0;
        while (at + len < n && s[at + len] != '\n') ++len;
        const char* l = s + at;
        at += len + 1;
        ++bad;
        if (len && l[len - 1] == '\r') --len;
        for (u64 i = 0; i < len; ++i) if ((u8)l[i] < 32 || l[i] == 127) return false;
        if (first) { if (!is(l, len, MAGIC)) return false; first = false; continue; }
        if (!len || l[0] == '#') continue;
        u64 k = 0;
        while (k < len && l[k] != '=') ++k;
        if (k == len) return false;
        const char* v = l + k + 1;
        u64 vn = len - k - 1;
        if (is(l, k, "tz")) {
            bool minus = vn && v[0] == '-';
            int x = 0;
            for (u64 i = minus; i < vn; ++i) { if (v[i] < '0' || v[i] > '9' || x > 1000) return false; x = x * 10 + v[i] - '0'; }
            if (vn == (u64)minus) return false;
            p.tz = minus ? -x : x;
            continue;
        }
        bool found = false;
        for (const Field& f : FIELDS) {
            if (!is(l, k, f.key)) continue;
            if (vn >= (u64)f.cap) return false;
            char* d = reinterpret_cast<char*>(&p) + f.at;
            __builtin_memcpy(d, v, vn);
            d[vn] = 0;
            found = true;
        }
        if (!found) return false;
    }
    if (first) return false;
    if (!sound(p)) return false;
    bad = 0;
    return true;
}

// Обратно в текст. 0 - значения негодные (перевод строки внутри, не та длина).
inline int render(const Preset& p, char* out, int cap) {
    if (!sound(p)) return 0;
    int n = 0;
    bool ok = true;
    auto put = [&](const char* s) { for (; *s; ++s) { if ((u8)*s < 32 || *s == 127) ok = false; if (n < cap - 1) out[n++] = *s; else ok = false; } };
    auto line = [&]() { if (n < cap - 1) out[n++] = '\n'; else ok = false; };
    put(MAGIC); line();
    for (const Field& f : FIELDS) {
        const char* v = reinterpret_cast<const char*>(&p) + f.at;
        if (!v[0]) continue;
        put(f.key); put("="); put(v); line();
    }
    if (p.tz != NO_TZ) {
        char t[8];
        int k = 7, v = p.tz < 0 ? -p.tz : p.tz;
        t[k] = 0;
        do t[--k] = (char)('0' + v % 10); while (v /= 10);
        put("tz="); put(p.tz < 0 ? "-" : ""); put(t + k); line();
    }
    out[n] = 0;
    return ok ? n : 0;
}
}
