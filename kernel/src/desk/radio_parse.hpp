// ЫвакОС - Радиоточка: список станций и разбор потока Icecast. Без ядра, проверяется
// тестом на хосте (test_radio).
#pragma once
#include "../types.h"

namespace yvak::desk::radio {
constexpr int MAX_STATIONS = 48, TITLE_CAP = 200;
struct Station { char name[48]; char url[256]; };

inline int copyPart(char* d, int cap, const char* a, const char* b) {
    while (a < b && (*a == ' ' || *a == '\t')) ++a;
    while (b > a && (b[-1] == ' ' || b[-1] == '\t' || b[-1] == '\r')) --b;
    int n = 0;
    while (a < b && n < cap - 1) d[n++] = *a++;
    // Не рвём букву пополам.
    if (a < b) while (n && ((u8)*a & 0xC0) == 0x80) { --n; --a; }
    d[n] = 0;
    return n;
}

inline bool startsWith(const char* s, const char* p) { while (*p) if (*s++ != *p++) return false; return true; }

// Строка "Название | http://адрес". Решётка в начале - заметка.
inline int parseStations(const char* t, int len, Station* out, int cap) {
    const char* e = t + len;
    if (len >= 3 && (u8)t[0] == 0xEF && (u8)t[1] == 0xBB && (u8)t[2] == 0xBF) t += 3;
    int n = 0;
    while (t < e && n < cap) {
        const char* nl = t;
        while (nl < e && *nl != '\n') ++nl;
        const char* bar = t;
        while (bar < nl && *bar != '|') ++bar;
        if (bar < nl && *t != '#') {
            Station& s = out[n];
            if (copyPart(s.name, sizeof(s.name), t, bar) && copyPart(s.url, sizeof(s.url), bar + 1, nl) &&
                (startsWith(s.url, "http://") || startsWith(s.url, "https://"))) ++n;
        }
        t = nl + 1;
    }
    return n;
}

struct Head { int status = 0; int metaInt = 0; int kbps = 0; char location[512] = ""; bool mp3 = true; };

inline char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
inline const char* headerValue(const char* line, const char* name) {
    while (*name) if (low(*line++) != *name++) return nullptr;
    if (*line++ != ':') return nullptr;
    while (*line == ' ') ++line;
    return line;
}
inline int toInt(const char* s) { int v = 0; while (*s >= '0' && *s <= '9' && v < 100000000) v = v * 10 + (*s++ - '0'); return v; }

// Одна строка заголовка ответа, без перевода строки. Первая - "HTTP/1.0 200 OK" или "ICY 200 OK".
inline void parseHead(const char* line, Head& h) {
    if (!h.status) {
        while (*line && *line != ' ') ++line;
        while (*line == ' ') ++line;
        h.status = toInt(line);
        return;
    }
    if (const char* v = headerValue(line, "icy-metaint")) h.metaInt = toInt(v);
    else if (const char* v = headerValue(line, "icy-br")) { if (!h.kbps) h.kbps = toInt(v); }
    else if (const char* v = headerValue(line, "location")) { int i = 0; for (; v[i] && i < 511; ++i) h.location[i] = v[i]; h.location[i] = 0; }
    else if (const char* v = headerValue(line, "content-type")) h.mp3 = !startsWith(v, "audio/") || startsWith(v, "audio/mpeg") || startsWith(v, "audio/mp3");
}

// Каждые metaInt байт звука сервер вставляет название песни. demux вырезает его: звук
// уходит в sink(data, n), сырое название (в кодировке станции) остаётся в title.
class Demux {
public:
    void reset(int metaInt) { every_ = metaInt; left_ = metaInt; meta_ = 0; len_ = 0; title[0] = 0; fresh = false; }
    template <class Sink> void feed(const u8* p, int n, Sink sink) {
        while (n > 0) {
            if (!every_) { sink(p, n); return; }
            if (left_ > 0) {
                int k = n < left_ ? n : left_;
                sink(p, k);
                p += k; n -= k; left_ -= k;
                if (!left_) meta_ = -1;
                continue;
            }
            u8 c = *p++; --n;
            if (meta_ < 0) { meta_ = c * 16; len_ = 0; if (!meta_) left_ = every_; continue; }
            if (len_ < (int)sizeof(buf_) - 1) buf_[len_++] = (char)c;
            if (--meta_ == 0) { buf_[len_] = 0; take(); left_ = every_; }
        }
    }
    char title[TITLE_CAP] = "";
    bool fresh = false;
private:
    int every_ = 0, left_ = 0, meta_ = 0, len_ = 0;
    char buf_[4096];
    void take() {
        const char* s = buf_;
        while (*s && !startsWith(s, "StreamTitle='")) ++s;
        if (!*s) return;
        s += 13;
        const char* e = s;
        while (*e && !(e[0] == '\'' && (e[1] == ';' || !e[1]))) ++e;
        copyPart(title, TITLE_CAP, s, e);
        fresh = true;
    }
};
}
