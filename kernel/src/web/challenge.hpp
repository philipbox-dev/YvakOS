// ЫвакОС - страницы-проверки "вы не робот". Cloudflare и Google вместо содержимого отдают
// капчу, которая работает только в большом браузере: запутанный скрипт проверяет DOM, canvas,
// мышь и отпечаток TLS. Пройти её браузер ЫвакОС не может, поэтому такую страницу узнаём
// и показываем вместо неё объяснение и тот же поиск в DuckDuckGo.
#pragma once
#include "../types.h"

namespace yvak::web {

enum Challenge : u8 {
    CH_NONE,
    CH_CLOUDFLARE,      // "Just a moment...", Turnstile
    CH_GOOGLE_SORRY,    // google.com/sorry: "необычный трафик", reCAPTCHA
    CH_GOOGLE_JS,       // поиск Google без JavaScript: страница "включите JavaScript"
    CH_CLOUDFLARE_BLOCK,// "Sorry, you have been blocked": капчи нет, владелец закрыл доступ
    CH_BOTWALL,         // чужая защита от ботов: DataDome, PerimeterX
};

namespace challenge_detail {
inline char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
inline int len(const char* s) { int n = 0; while (s[n]) ++n; return n; }
inline bool at(const char* s, u64 n, u64 i, const char* p) {
    for (u64 k = 0; p[k]; ++k) if (i + k >= n || low(s[i + k]) != low(p[k])) return false;
    return true;
}
inline bool has(const char* s, u64 n, const char* p) {
    for (u64 i = 0; i < n; ++i) if (at(s, n, i, p)) return true;
    return false;
}
inline const char* afterScheme(const char* url) {
    for (const char* q = url; *q; ++q) if (q[0] == ':' && q[1] == '/' && q[2] == '/') return q + 3;
    return url;
}
// Хост адреса: до первого '/', '?', '#' или ':'.
inline void host(const char* url, char* out, int cap) {
    const char* s = afterScheme(url);
    int k = 0;
    while (*s && *s != '/' && *s != '?' && *s != '#' && *s != ':' && k < cap - 1) out[k++] = low(*s++);
    out[k] = 0;
}
inline bool isGoogle(const char* url) {
    char h[128];
    host(url, h, sizeof(h));
    return has(h, (u64)len(h), "google.");
}
inline const char* path(const char* url) {
    const char* s = afterScheme(url);
    while (*s && *s != '/' && *s != '?') ++s;
    return s;
}
inline int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = low(c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}
// Один проход %XX-раскодирования на месте. Возвращает, было ли что раскодировать.
inline bool unpct(char* s) {
    bool any = false;
    int r = 0, w = 0;
    while (s[r]) {
        int a = s[r] == '%' ? hexv(s[r + 1]) : -1;
        int b = a >= 0 ? hexv(s[r + 2]) : -1;
        if (b >= 0) { s[w++] = (char)(a * 16 + b); r += 3; any = true; }
        else s[w++] = s[r++];
    }
    s[w] = 0;
    return any;
}
}  // namespace challenge_detail

// body может быть без нуля в конце, смотрим ровно len байт.
inline Challenge challengeKind(const char* url, const char* body, u64 len) {
    using namespace challenge_detail;
    // _cf_chl_opt есть только на самой странице проверки, а не на обычных страницах за Cloudflare.
    if (has(body, len, "_cf_chl_opt") || has(body, len, "cf-browser-verification")) return CH_CLOUDFLARE;
    if (has(body, len, "cf-error-details") && has(body, len, "you have been blocked")) return CH_CLOUDFLARE_BLOCK;
    if (has(body, len, "captcha-delivery.com") || has(body, len, "px-captcha")) return CH_BOTWALL;
    if (!isGoogle(url)) return CH_NONE;
    const char* p = path(url);
    if (at(p, (u64)challenge_detail::len(p), 0, "/sorry/")) return CH_GOOGLE_SORRY;
    if (has(body, len, "/httpservice/retry/enablejs")) return CH_GOOGLE_JS;
    return CH_NONE;
}

// Поисковый запрос из адреса: q= прямо в адресе или внутри continue= у google.com/sorry,
// где разделители закодированы (%3Fq%3D...%26). Ответ уже раскодирован, '+' стал пробелом.
inline bool searchQuery(const char* url, char* out, int cap) {
    using namespace challenge_detail;
    static const char* const STARTS[] = { "?q=", "&q=", "%3Fq%3D", "%26q%3D", "?text=", "&text=" };
    const u64 n = (u64)len(url);
    u64 from = n;
    for (u64 i = 0; i < n && from == n; ++i)
        for (const char* s : STARTS) if (at(url, n, i, s)) { from = i + (u64)len(s); break; }
    if (from == n) return false;
    int k = 0;
    for (u64 i = from; i < n && k < cap - 1; ++i) {
        if (url[i] == '&' || url[i] == '#' || at(url, n, i, "%26")) break;
        out[k++] = url[i];
    }
    out[k] = 0;
    // continue= бывает закодирован дважды: раскрываем, пока есть что.
    for (int pass = 0; pass < 3 && unpct(out); ++pass) {}
    for (char* c = out; *c; ++c) if (*c == '+') *c = ' ';
    return out[0] != 0;
}

}  // namespace yvak::web
