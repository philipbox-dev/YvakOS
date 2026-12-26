// ЫвакОС - заголовок subscription-userinfo: "upload=1; download=2; total=3; expire=4".
// Тест: tests/test_vpn_sub.cpp.
#pragma once
#include "../types.h"

namespace yvak::vpn {
struct UserInfo {
    yvak::u64 used = 0, total = 0, expire = 0;   // байты и время Unix
    bool valid = false;
};

inline UserInfo parseUserInfo(const char* v) {
    UserInfo u;
    yvak::u64 up = 0, down = 0;
    for (const char* p = v; p && *p;) {
        while (*p == ' ' || *p == ';') ++p;
        const char* k = p;
        while (*p && *p != '=' && *p != ';') ++p;
        if (*p != '=') continue;
        int klen = (int)(p - k);
        ++p;
        yvak::u64 n = 0;
        while (*p >= '0' && *p <= '9') n = n * 10 + (yvak::u64)(*p++ - '0');
        while (*p && *p != ';') ++p;
        auto is = [&](const char* s) { int i = 0; while (i < klen && s[i] && k[i] == s[i]) ++i; return i == klen && !s[i]; };
        if (is("upload")) up = n;
        else if (is("download")) down = n;
        else if (is("total")) u.total = n;
        else if (is("expire")) u.expire = n;
        else continue;
        u.valid = true;
    }
    u.used = up + down;
    return u;
}

// "12,3 из 100 ГБ" или "12,3 ГБ, без лимита". Возвращает длину.
inline int formatTraffic(const UserInfo& u, char* out, int cap) {
    int k = 0;
    auto put = [&](const char* s) { while (*s && k < cap - 1) out[k++] = *s++; };
    auto gb = [&](yvak::u64 b) {
        yvak::u64 tenths = (b * 10 + (1ull << 29)) >> 30;
        char d[24];
        int n = 0;
        yvak::u64 w = tenths / 10;
        do { d[n++] = (char)('0' + w % 10); w /= 10; } while (w);
        while (n && k < cap - 1) out[k++] = d[--n];
        if (k < cap - 2) { out[k++] = ','; out[k++] = (char)('0' + tenths % 10); }
    };
    if (cap <= 0) return 0;
    gb(u.used);
    if (u.total) { put(" из "); gb(u.total); put(" ГБ"); }
    else put(" ГБ, без лимита");
    out[k] = 0;
    return k;
}
}
