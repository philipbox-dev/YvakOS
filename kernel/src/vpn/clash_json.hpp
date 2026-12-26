// ЫвакОС - ответ clash_api sing-box на GET /proxies: для каждой записи имя, какой
// сервер сейчас выбран (у групп) и последняя задержка. Маленький разбор JSON без
// памяти: только пропуск значений и чтение строк. Тест: tests/test_vpn_clash.cpp.
#pragma once
#include "../types.h"

namespace yvak::vpn::clash {
struct Proxy {
    char name[128];
    char now[128];        // у группы: выбранный сервер, иначе пусто
    int delay;            // мс; 0 - проверка не прошла; -1 - ещё не проверяли
};

namespace detail {
inline const char* ws(const char* p, const char* e) { while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p; return p; }

inline void putUtf8(char* out, int cap, int& k, yvak::u32 c) {
    char b[4];
    int n = 0;
    if (c < 0x80) b[n++] = (char)c;
    else if (c < 0x800) { b[n++] = (char)(0xC0 | c >> 6); b[n++] = (char)(0x80 | (c & 0x3F)); }
    else { b[n++] = (char)(0xE0 | c >> 12); b[n++] = (char)(0x80 | ((c >> 6) & 0x3F)); b[n++] = (char)(0x80 | (c & 0x3F)); }
    for (int i = 0; i < n && k < cap - 1; ++i) out[k++] = b[i];
}

inline int hex(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

// p на '"'. Возвращает позицию после закрывающей кавычки, nullptr - битая строка.
inline const char* str(const char* p, const char* e, char* out, int cap) {
    int k = 0;
    if (p >= e || *p != '"') return nullptr;
    for (++p; p < e; ++p) {
        if (*p == '"') { if (out && cap > 0) out[k] = 0; return p + 1; }
        if (*p != '\\') { if (out && k < cap - 1) out[k++] = *p; continue; }
        if (++p >= e) return nullptr;
        char c = *p;
        if (c == 'u') {
            if (e - p < 5) return nullptr;
            yvak::u32 v = 0;
            for (int i = 1; i <= 4; ++i) { int h = hex(p[i]); if (h < 0) return nullptr; v = v << 4 | (yvak::u32)h; }
            p += 4;
            // Суррогатная пара: эмодзи флагов в именах серверов.
            if (v >= 0xD800 && v < 0xDC00 && e - p > 6 && p[1] == '\\' && p[2] == 'u') {
                yvak::u32 lo = 0;
                bool ok = true;
                for (int i = 3; i <= 6; ++i) { int h = hex(p[i]); if (h < 0) { ok = false; break; } lo = lo << 4 | (yvak::u32)h; }
                if (ok && lo >= 0xDC00 && lo < 0xE000) {
                    v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00);
                    p += 6;
                    if (out && k < cap - 4) {
                        out[k++] = (char)(0xF0 | v >> 18); out[k++] = (char)(0x80 | ((v >> 12) & 0x3F));
                        out[k++] = (char)(0x80 | ((v >> 6) & 0x3F)); out[k++] = (char)(0x80 | (v & 0x3F));
                    }
                    continue;
                }
            }
            if (out) putUtf8(out, cap, k, v);
            continue;
        }
        char r = c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' ? '\b' : c == 'f' ? '\f' : c;
        if (out && k < cap - 1) out[k++] = r;
    }
    return nullptr;
}

inline const char* skip(const char* p, const char* e, int depth = 0) {
    p = ws(p, e);
    if (p >= e || depth > 32) return nullptr;
    if (*p == '"') return str(p, e, nullptr, 0);
    if (*p == '{' || *p == '[') {
        char close = *p == '{' ? '}' : ']';
        bool obj = *p == '{';
        p = ws(p + 1, e);
        if (p < e && *p == close) return p + 1;
        for (;;) {
            if (obj) {
                p = str(ws(p, e), e, nullptr, 0);
                if (!p) return nullptr;
                p = ws(p, e);
                if (p >= e || *p != ':') return nullptr;
                ++p;
            }
            p = skip(p, e, depth + 1);
            if (!p) return nullptr;
            p = ws(p, e);
            if (p >= e) return nullptr;
            if (*p == ',') { ++p; continue; }
            if (*p == close) return p + 1;
            return nullptr;
        }
    }
    while (p < e && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') ++p;
    return p;
}

inline int number(const char* p, const char* e) {
    int v = 0;
    p = ws(p, e);
    while (p < e && *p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
    return v;
}

// Обойти члены объекта [p на '{']: fn(ключ, начало значения, конец).
template <class Fn>
inline const char* members(const char* p, const char* e, Fn fn) {
    p = ws(p, e);
    if (p >= e || *p != '{') return nullptr;
    p = ws(p + 1, e);
    if (p < e && *p == '}') return p + 1;
    char key[128];
    for (;;) {
        p = str(ws(p, e), e, key, sizeof key);
        if (!p) return nullptr;
        p = ws(p, e);
        if (p >= e || *p != ':') return nullptr;
        const char* v = ws(p + 1, e);
        const char* end = skip(v, e);
        if (!end) return nullptr;
        fn(key, v, end);
        p = ws(end, e);
        if (p < e && *p == ',') { ++p; continue; }
        return p < e && *p == '}' ? p + 1 : nullptr;
    }
}

inline bool same(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }
}

// Сколько записей положено в out; -1 - ответ не разобрался.
inline int parseProxies(const char* json, int n, Proxy* out, int cap) {
    using namespace detail;
    const char* e = json + n;
    int count = 0;
    bool found = false;
    const char* ok = members(json, e, [&](const char* key, const char* v, const char* ve) {
        if (!same(key, "proxies")) return;
        found = true;
        members(v, ve, [&](const char* name, const char* pv, const char* pe) {
            if (count >= cap) return;
            Proxy& x = out[count++];
            int k = 0;
            while (name[k] && k < 127) { x.name[k] = name[k]; ++k; }
            x.name[k] = 0;
            x.now[0] = 0;
            x.delay = -1;
            members(pv, pe, [&](const char* f, const char* fv, const char* fe) {
                if (same(f, "now") && *fv == '"') str(fv, fe, x.now, sizeof x.now);
                if (!same(f, "history") || *fv != '[') return;
                // Последний элемент истории - самая свежая проверка.
                const char* last = nullptr;
                const char* p = ws(fv + 1, fe);
                while (p && p < fe && *p == '{') {
                    last = p;
                    p = skip(p, fe);
                    if (p) p = ws(p, fe);
                    if (p && p < fe && *p == ',') p = ws(p + 1, fe);
                }
                if (!last) return;
                members(last, fe, [&](const char* hk, const char* hv, const char*) {
                    if (same(hk, "delay")) x.delay = number(hv, fe);
                });
            });
        });
    });
    return ok && found ? count : -1;
}
}
