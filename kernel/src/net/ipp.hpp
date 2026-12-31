// ЫвакОС - IPP (печать по сети, RFC 8010) и разбор ответа mDNS с адресами принтеров.
// Чистая логика, проверяется на хосте (tests/test_print.cpp). Чужим данным не верим: все
// длины сверяются с концом буфера.
#pragma once
#include "../types.h"
#include "../lib/string.h"
#include "../doc/rich.hpp"

namespace yvak::net::ipp {
enum Op : u16 { OP_PRINT_JOB = 2, OP_CANCEL_JOB = 8, OP_GET_JOBS = 0x000A, OP_GET_JOB = 9, OP_GET_PRINTER = 11 };
enum Tag : u8 { T_OPERATION = 1, T_JOB = 2, T_END = 3, T_INTEGER = 0x21, T_BOOLEAN = 0x22, T_ENUM = 0x23, T_RESOLUTION = 0x32,
                T_BEGIN_COLLECTION = 0x34, T_END_COLLECTION = 0x37, T_NAME = 0x42, T_KEYWORD = 0x44, T_URI = 0x45,
                T_CHARSET = 0x47, T_LANGUAGE = 0x48, T_MIME = 0x49 };

constexpr const char* USER = "yvakos";                     // под этим именем работа видна на принтере

struct Request : doc::Text {
    Request(u16 op, const char* uri) {
        u8 h[8] = { 1, 1, (u8)(op >> 8), (u8)op, 0, 0, 0, 1 };
        append((const char*)h, 8);
        group(T_OPERATION);
        text(T_CHARSET, "attributes-charset", "utf-8");
        text(T_LANGUAGE, "attributes-natural-language", "ru");
        text(T_URI, "printer-uri", uri);
        text(T_NAME, "requesting-user-name", USER);
    }
    void group(u8 g) { push((char)g); }
    void value(u8 tag, const char* name, const void* v, int n) {
        int k = (int)strlen(name);
        push((char)tag); len(k); add(name, (u64)k); len(n); add((const char*)v, (u64)n);
    }
    void text(u8 tag, const char* name, const char* v) { value(tag, name, v, (int)strlen(v)); }
    void number(u8 tag, const char* name, u32 v) { u8 b[4] = { (u8)(v >> 24), (u8)(v >> 16), (u8)(v >> 8), (u8)v }; value(tag, name, b, 4); }
    void end() { push((char)T_END); }
private:
    void len(int n) { push((char)(n >> 8)); push((char)n); }
};

// Обход ответа: fn(name, tag, value, n) на каждое значение, у списков имя повторяется.
// Содержимое наборов (collection) пропускается. false - ответ битый. status - код IPP.
template <class F> bool parse(const u8* d, u64 n, u16& status, F fn) {
    if (n < 9) return false;
    status = (u16)(d[2] << 8 | d[3]);
    char name[64] = "";
    int depth = 0;
    for (u64 i = 8; i < n;) {
        u8 tag = d[i++];
        if (tag == T_END) return true;
        if (tag < 0x10) { name[0] = 0; continue; }
        if (i + 2 > n) return false;
        u64 k = (u64)(d[i] << 8 | d[i + 1]); i += 2;
        if (i + k + 2 > n) return false;
        if (k && !depth) { u64 c = k < 63 ? k : 63; memcpy(name, d + i, c); name[c] = 0; }
        i += k;
        u64 v = (u64)(d[i] << 8 | d[i + 1]); i += 2;
        if (i + v > n) return false;
        if (tag == T_BEGIN_COLLECTION) ++depth;
        else if (tag == T_END_COLLECTION) { if (depth) --depth; }
        else if (!depth && name[0]) fn((const char*)name, tag, d + i, (int)v);
        i += v;
    }
    return false;
}
inline u32 num(const u8* v, int n) { return n >= 4 ? (u32)v[0] << 24 | (u32)v[1] << 16 | (u32)v[2] << 8 | v[3] : 0; }
inline bool is(const u8* v, int n, const char* s) { return (int)strlen(s) == n && !memcmp(v, s, (u64)n); }

// ---- ответ HTTP ----
// 1 - пришёл целиком, 0 - ещё не весь, -1 - битый. Тело складывается в body. eof - больше не будет.
inline int httpReply(const u8* d, u64 n, bool eof, int& status, doc::Text& body) {
    u64 at = 0;
    for (;;) {
        u64 e = at;
        while (e + 4 <= n && memcmp(d + e, "\r\n\r\n", 4)) ++e;
        if (e + 4 > n) return eof || n - at > 32768 ? -1 : 0;
        if (n - at < 12 || memcmp(d + at, "HTTP/1.", 7)) return -1;
        status = 0;
        for (u64 i = at + 9; i < at + 12; ++i) { if (d[i] < '0' || d[i] > '9') return -1; status = status * 10 + (d[i] - '0'); }
        i64 length = -1; bool chunked = false;
        for (u64 i = at; i < e;) {                                    // строки заголовка
            u64 z = i; while (z < e && d[z] != '\r') ++z;
            auto head = [&](const char* s) { u64 q = 0; for (; s[q]; ++q) { u8 c = i + q < z ? d[i + q] : 0; if (c >= 'A' && c <= 'Z') c = (u8)(c + 32); if (c != (u8)s[q]) return false; } return true; };
            if (head("content-length:")) { length = 0; for (u64 q = i + 15; q < z; ++q) if (d[q] >= '0' && d[q] <= '9') { length = length * 10 + (d[q] - '0'); if (length > (64 << 20)) return -1; } }
            if (head("transfer-encoding: chunked")) chunked = true;
            i = z + 2;
        }
        at = e + 4;
        if (status / 100 == 1) continue;                               // "100 Continue"
        body.clear();
        if (!chunked) {
            if (length < 0) { if (!eof) return 0; length = (i64)(n - at); }
            if (n - at < (u64)length) return eof ? -1 : 0;
            body.add((const char*)d + at, (u64)length);
            return 1;
        }
        for (;;) {
            u64 z = at; while (z < n && d[z] != '\n') ++z;
            if (z >= n) return eof ? -1 : 0;
            u64 k = 0; int digits = 0;
            for (u64 q = at; q < z; ++q) {
                int v = d[q] >= '0' && d[q] <= '9' ? d[q] - '0' : (d[q] | 32) >= 'a' && (d[q] | 32) <= 'f' ? (d[q] | 32) - 'a' + 10 : -1;
                if (v < 0) break;
                if (++digits > 7) return -1;
                k = k * 16 + (u64)v;
            }
            if (!digits) return -1;
            if (!k) return 1;
            at = z + 1;
            if (n - at < k + 2) return eof ? -1 : 0;
            body.add((const char*)d + at, k);
            at += k + 2;
        }
    }
}

// ---- mDNS ----
constexpr const char* SERVICE = "_ipp._tcp.local";
struct Found { char name[64]; char path[64]; u16 port; };

inline int mdnsQuery(u8* o, const char* service = SERVICE) {                                          // PTR с просьбой ответить прямо нам
    const u8 h[12] = { 0, 7, 0, 0, 0, 1 }; memcpy(o, h, 12);
    int k = 12;
    for (const char* s = service; *s;) { int n = 0; while (s[n] && s[n] != '.') ++n; o[k++] = (u8)n; memcpy(o + k, s, (u64)n); k += n; s += n; if (*s) ++s; }
    o[k++] = 0; o[k++] = 0; o[k++] = 12; o[k++] = 0x80; o[k++] = 1;
    return k;
}

// Имя из пакета точками. Возвращает место после имени или -1. first - длина первой метки.
inline int mdnsName(const u8* d, int n, int at, char* out, int cap, int* first = nullptr) {
    int k = 0, end = -1;
    if (first) *first = 0;
    for (int hops = 0; hops < 64; ++hops) {
        if (at < 0 || at >= n) return -1;
        int l = d[at];
        if (l >= 0xC0) { if (at + 1 >= n) return -1; if (end < 0) end = at + 2; at = (l & 63) << 8 | d[at + 1]; continue; }
        if (l > 63 || at + 1 + l > n) return -1;
        if (!l) { out[k] = 0; return end < 0 ? at + 1 : end; }
        if (k) { if (k + 1 >= cap) return -1; out[k++] = '.'; }
        if (k + l >= cap) return -1;
        memcpy(out + k, d + at + 1, (u64)l); k += l;
        if (first && !*first) *first = l;
        at += 1 + l;
    }
    return -1;
}

// Принтеры из одного ответа: у кого есть SRV. Имя - первая метка, путь - из TXT rp=.
inline int mdnsParse(const u8* d, int n, Found* out, int cap, const char* service = SERVICE) {
    if (n < 12 || !(d[2] & 0x80)) return 0;
    int qd = d[4] << 8 | d[5], rr = (d[6] << 8 | d[7]) + (d[8] << 8 | d[9]) + (d[10] << 8 | d[11]), at = 12, found = 0;
    char name[256];
    for (int i = 0; i < qd; ++i) { at = mdnsName(d, n, at, name, sizeof(name)); if (at < 0 || (at += 4) > n) return 0; }
    const int ks = (int)strlen(service);
    for (int i = 0; i < rr; ++i) {
        int first = 0;
        at = mdnsName(d, n, at, name, sizeof(name), &first);
        if (at < 0 || at + 10 > n) break;
        int type = d[at] << 8 | d[at + 1], len = d[at + 8] << 8 | d[at + 9];
        at += 10;
        if (at + len > n) break;
        int kn = (int)strlen(name);
        if ((type == 33 || type == 16) && first && first < kn && first + 1 + ks == kn && !strcmp(name + first + 1, service)) {
            name[first] = 0;
            int k = 0;
            while (k < found && strncmp(out[k].name, name, 63)) ++k;
            if (k == found && found < cap) { Found& f = out[found++]; memset(&f, 0, sizeof(f)); memcpy(f.name, name, (u64)(first < 63 ? first : 63)); }
            if (k < found && type == 33 && len >= 7) out[k].port = (u16)(d[at + 4] << 8 | d[at + 5]);
            if (k < found && type == 16)
                for (int q = at; q < at + len;) {
                    int l = d[q++];
                    if (q + l > at + len) break;
                    if (l > 3 && !memcmp(d + q, "rp=", 3) && l - 3 < 63) { memcpy(out[k].path, d + q + 3, (u64)(l - 3)); out[k].path[l - 3] = 0; }
                    q += l;
                }
        }
        at += len;
    }
    int good = 0;
    for (int i = 0; i < found; ++i) if (out[i].port) out[good++] = out[i];
    return good;
}

// "1-3, 5" -> номера с нуля. Пусто - все. Возвращает сколько, -1 - не понять.
inline int pageList(const char* s, int pages, int* out, int cap) {
    int n = 0; bool any = false;
    for (const char* p = s;;) {
        while (*p == ' ' || *p == ',' || *p == ';') ++p;
        if (!*p) break;
        auto num = [&]() { if (*p < '0' || *p > '9') return -1; int v = 0; while (*p >= '0' && *p <= '9') { v = v < 100000 ? v * 10 + (*p - '0') : v; ++p; } return v; };
        any = true;
        int a = num(), b = a;
        while (*p == ' ') ++p;
        if (a > 0 && *p == '-') { ++p; while (*p == ' ') ++p; b = *p ? num() : pages; }
        if (a < 1 || b < a || a > pages) return -1;
        for (int i = a; i <= b && i <= pages && n < cap; ++i) out[n++] = i - 1;
    }
    if (!any) for (int i = 0; i < pages && n < cap; ++i) out[n++] = i;
    return n;
}
}
