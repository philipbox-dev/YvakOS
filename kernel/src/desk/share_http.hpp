// ЫвакОС - разбор запроса для передачи файлов на телефон: строка запроса, длина тела, имя
// файла из адреса. Без сети и диска, проверяет tests/test_share.cpp.
#pragma once
#include "../types.h"

namespace yvak::desk::share {
constexpr int TOKEN_LEN = 20;
enum What { W_BAD, W_PAGE, W_FILE, W_UPLOAD, W_STATE };
struct Request { What what = W_BAD; int file = -1; bool sized = false; u64 length = 0; char name[256] = ""; };

namespace detail {
inline int hex(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }
inline bool eat(const char*& p, const char* e, const char* w) {
    const char* q = p;
    for (; *w; ++w, ++q) if (q >= e || *q != *w) return false;
    p = q;
    return true;
}
}

// Имя из адреса в имя файла: без путей, управляющих и запрещённых знаков, без точки впереди.
inline void fileName(const char* p, const char* e, char* out, int cap) {
    int n = 0;
    while (p < e && n < cap - 1) {
        char c = *p++;
        if (c == '%' && p + 1 < e && detail::hex(p[0]) >= 0 && detail::hex(p[1]) >= 0) { c = (char)(detail::hex(p[0]) << 4 | detail::hex(p[1])); p += 2; }
        bool bad = (u8)c < 32 || c == 127 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|';
        if (bad) c = '_';
        if (!n && (c == '.' || c == ' ')) continue;
        out[n++] = c;
    }
    // Разорванную в конце букву убираем целиком.
    int i = n;
    while (i > 0 && ((u8)out[i - 1] & 0xC0) == 0x80) --i;
    if (i > 0 && (u8)out[i - 1] >= 0xC0) {
        u8 h = (u8)out[i - 1];
        int need = h >= 0xF0 ? 4 : h >= 0xE0 ? 3 : 2;
        if (n - (i - 1) < need) n = i - 1;
    } else if (i < n) n = i;
    while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '.')) --n;
    out[n] = 0;
}

// Где кончаются заголовки (за пустой строкой), 0 - ещё не все пришли.
inline int headEnd(const char* s, int n) {
    for (int i = 3; i < n; ++i) if (s[i] == '\n' && s[i - 1] == '\r' && s[i - 2] == '\n' && s[i - 3] == '\r') return i + 1;
    return 0;
}

// Чужому, кто не знает token, на всё один ответ: W_BAD.
inline Request parse(const char* s, int n, const char* token) {
    Request r;
    const char *p = s, *e = s + n, *line = s;
    while (line < e && *line != '\r' && *line != '\n') ++line;
    bool post = detail::eat(p, line, "POST /");
    if (!post && !detail::eat(p, line, "GET /")) return r;
    int diff = 0;
    for (int i = 0; i < TOKEN_LEN; ++i) { if (p + i >= line) return r; diff |= p[i] ^ token[i]; }
    p += TOKEN_LEN;
    if (diff || !token[0]) return r;
    const char* end = p;
    while (end < line && *end != ' ') ++end;
    if (!post) {
        if (p == end || (*p == '/' && p + 1 == end)) { r.what = W_PAGE; return r; }
        if (detail::eat(p, end, "/state") && p == end) { r.what = W_STATE; return r; }
        if (!detail::eat(p, end, "/f/")) return r;
        int v = 0, digits = 0;
        while (p < end && *p >= '0' && *p <= '9' && digits < 4) { v = v * 10 + (*p++ - '0'); ++digits; }
        if (digits && p == end) { r.what = W_FILE; r.file = v; }
        return r;
    }
    if (!detail::eat(p, end, "/up?name=")) return r;
    fileName(p, end, r.name, sizeof(r.name));
    // Длина тела обязательна: по кускам браузеры файлы не шлют.
    for (const char* q = line; q < e;) {
        while (q < e && (*q == '\r' || *q == '\n')) ++q;
        static const char KEY[] = "content-length:";
        int i = 0;
        while (KEY[i] && q + i < e && ((q[i] >= 'A' && q[i] <= 'Z') ? q[i] + 32 : q[i]) == KEY[i]) ++i;
        if (!KEY[i]) {
            q += i;
            while (q < e && *q == ' ') ++q;
            u64 v = 0;
            int digits = 0;
            while (q < e && *q >= '0' && *q <= '9' && digits < 15) { v = v * 10 + (u64)(*q++ - '0'); ++digits; }
            if (digits && q < e && *q == '\r') { r.sized = true; r.length = v; }
        }
        while (q < e && *q != '\n') ++q;
    }
    if (r.sized) r.what = W_UPLOAD;
    return r;
}

// Имя для заголовка filename*=UTF-8''...
inline int percentName(const char* s, char* out, int cap) {
    static const char H[] = "0123456789ABCDEF";
    int n = 0;
    for (; *s && n + 4 < cap; ++s) {
        char c = *s;
        bool plain = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == '_';
        if (plain) out[n++] = c;
        else { out[n++] = '%'; out[n++] = H[(u8)c >> 4]; out[n++] = H[(u8)c & 15]; }
    }
    out[n] = 0;
    return n;
}
}
