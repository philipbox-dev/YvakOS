// ЫвакОС - адреса сетевых папок и поиск компьютеров: NetBIOS, mDNS, WS-Discovery.
// Только разбор и сборка пакетов (tests/test_smb.cpp).
#pragma once
#include "ipp.hpp"

namespace yvak::net::smb {
constexpr u16 PORT = 445;
struct Address { char host[96]; char share[96]; char dir[256]; u16 port; };

// \\сервер\папка\дальше, //сервер/папка, smb://сервер:порт/папка или просто имя сервера.
inline bool parseAddress(const char* s, Address& a) {
    memset(&a, 0, sizeof(a));
    a.port = PORT;
    while (*s == ' ') ++s;
    if ((s[0] | 32) == 's' && (s[1] | 32) == 'm' && (s[2] | 32) == 'b' && s[3] == ':') s += 4;
    auto slash = [](char c) { return c == '/' || c == '\\'; };
    while (slash(*s)) ++s;
    int n = 0;
    for (; *s && !slash(*s) && *s != ':'; ++s) {
        if ((u8)*s <= 32 || *s == '@' || n >= (int)sizeof(a.host) - 1) { if (*s == ' ' && !s[1]) break; return false; }
        a.host[n++] = *s;
    }
    if (*s == ':') {
        u32 p = 0; int digits = 0;
        for (++s; *s >= '0' && *s <= '9' && digits < 6; ++s, ++digits) p = p * 10 + (u32)(*s - '0');
        if (!digits || !p || p > 65535) return false;
        a.port = (u16)p;
    }
    if (*s && !slash(*s) && *s != ' ') return false;
    while (slash(*s)) ++s;
    n = 0;
    for (; *s && !slash(*s); ++s) { if ((u8)*s < 32 || n >= (int)sizeof(a.share) - 1) return false; a.share[n++] = *s; }
    while (n && a.share[n - 1] == ' ') a.share[--n] = 0;
    while (slash(*s)) ++s;
    n = 0;
    for (; *s; ++s) { if ((u8)*s < 32 || n >= (int)sizeof(a.dir) - 1) return false; a.dir[n++] = *s == '\\' ? '/' : *s; }
    while (n && (a.dir[n - 1] == '/' || a.dir[n - 1] == ' ')) a.dir[--n] = 0;
    for (const char* p = a.dir; *p;) {                                   // ".." наружу не пускаем
        int k = 0; while (p[k] && p[k] != '/') ++k;
        if (k == 2 && p[0] == '.' && p[1] == '.') return false;
        p += k; while (*p == '/') ++p;
    }
    return a.host[0] != 0;
}

// ---- NetBIOS ----
// Вопрос "какой адрес у имени" (всем в сети) или, без имени, "как тебя зовут" (одному компьютеру).
inline int nbQuery(const char* name, u8* o) {
    memset(o, 0, 12);
    o[1] = 9; o[2] = name ? 1 : 0; o[3] = name ? 0x10 : 0; o[5] = 1; o[12] = 32;
    for (int i = 0, end = 0; i < 16; ++i) {
        u8 c;
        if (!name) c = i ? 0 : '*';
        else if (i == 15) c = 0x20;
        else { if (!end && !name[i]) end = 1; c = end ? ' ' : (u8)name[i]; if (c >= 'a' && c <= 'z') c -= 32; }
        o[13 + i * 2] = (u8)('A' + (c >> 4)); o[14 + i * 2] = (u8)('A' + (c & 15));
    }
    o[45] = 0; o[46] = 0; o[47] = name ? 0x20 : 0x21; o[48] = 0; o[49] = 1;
    return 50;
}
inline int nbData(const u8* d, int n, int type, int& len) {              // где лежат данные ответа
    if (n < 12 || !(d[2] & 0x80) || (d[3] & 15) || (d[6] << 8 | d[7]) < 1) return -1;
    char t[256];
    int at = ipp::mdnsName(d, n, 12, t, sizeof(t));
    if (at < 0 || at + 10 > n || (d[at] << 8 | d[at + 1]) != type) return -1;
    len = d[at + 8] << 8 | d[at + 9];
    at += 10;
    return at + len <= n ? at : -1;
}
inline bool nbAddress(const u8* d, int n, u32& ip) {
    int l = 0, at = nbData(d, n, 0x20, l);
    if (at < 0 || l < 6) return false;
    ip = (u32)d[at + 2] << 24 | (u32)d[at + 3] << 16 | (u32)d[at + 4] << 8 | d[at + 5];
    return ip != 0;
}
inline bool nbName(const u8* d, int n, char out[16]) {
    int l = 0, at = nbData(d, n, 0x21, l);
    if (at < 0 || l < 1) return false;
    for (int i = 0; i < d[at] && 1 + (i + 1) * 18 <= l; ++i) {
        const u8* e = d + at + 1 + i * 18;
        if (e[15] != 0x20 || (e[16] & 0x80)) continue;                   // служба файлов, не имя группы
        int k = 15; while (k && (e[k - 1] == ' ' || !e[k - 1])) --k;
        for (int j = 0; j < k; ++j) out[j] = e[j] > 32 && e[j] < 127 ? (char)e[j] : '?';
        out[k] = 0;
        return k > 0;
    }
    return false;
}

// ---- имя.local ----
inline int localQuery(const char* host, u8* o, int cap) {                // адрес компьютера по mDNS
    memset(o, 0, 12); o[1] = 7; o[5] = 1;
    int k = 12;
    for (const char* s = host; *s;) {
        int n = 0; while (s[n] && s[n] != '.') ++n;
        if (!n || n > 63 || k + n + 6 > cap) return -1;
        o[k++] = (u8)n; memcpy(o + k, s, (u64)n); k += n; s += n; if (*s) ++s;
    }
    o[k++] = 0; o[k++] = 0; o[k++] = 1; o[k++] = 0x80; o[k++] = 1;
    return k;
}
inline bool localAddress(const u8* d, int n, const char* host, u32& ip) {
    if (n < 12 || !(d[2] & 0x80)) return false;
    int qd = d[4] << 8 | d[5], rr = (d[6] << 8 | d[7]) + (d[8] << 8 | d[9]) + (d[10] << 8 | d[11]), at = 12;
    char t[256];
    for (int i = 0; i < qd; ++i) { at = ipp::mdnsName(d, n, at, t, sizeof(t)); if (at < 0 || (at += 4) > n) return false; }
    for (int i = 0; i < rr; ++i) {
        at = ipp::mdnsName(d, n, at, t, sizeof(t));
        if (at < 0 || at + 10 > n) return false;
        int type = d[at] << 8 | d[at + 1], len = d[at + 8] << 8 | d[at + 9];
        at += 10;
        if (at + len > n) return false;
        int k = 0; auto low = [](char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; };
        while (t[k] && low(t[k]) == low(host[k])) ++k;
        if (type == 1 && len == 4 && !t[k] && !host[k]) { ip = (u32)d[at] << 24 | (u32)d[at + 1] << 16 | (u32)d[at + 2] << 8 | d[at + 3]; return true; }
        at += len;
    }
    return false;
}

// ---- WS-Discovery: так находятся компьютеры с Windows ----
constexpr const char* WSD_A = "<?xml version=\"1.0\" encoding=\"utf-8\"?><soap:Envelope xmlns:soap=\"http://www.w3.org/2003/05/soap-envelope\" "
    "xmlns:wsa=\"http://schemas.xmlsoap.org/ws/2004/08/addressing\" xmlns:wsd=\"http://schemas.xmlsoap.org/ws/2005/04/discovery\" "
    "xmlns:wsdp=\"http://schemas.xmlsoap.org/ws/2006/02/devprof\"><soap:Header><wsa:To>urn:schemas-xmlsoap-org:ws:2005:04:discovery</wsa:To>"
    "<wsa:Action>http://schemas.xmlsoap.org/ws/2005/04/discovery/Probe</wsa:Action><wsa:MessageID>urn:uuid:";
constexpr const char* WSD_B = "</wsa:MessageID></soap:Header><soap:Body><wsd:Probe><wsd:Types>wsdp:Device</wsd:Types></wsd:Probe></soap:Body></soap:Envelope>";
inline int wsdProbe(const u8 rnd[16], char* o, int cap) {
    int k = 0;
    auto add = [&](const char* s) { while (*s && k < cap - 1) o[k++] = *s++; o[k] = 0; };
    add(WSD_A);
    for (int i = 0; i < 16; ++i) { const char* H = "0123456789abcdef"; char t[4] = { H[rnd[i] >> 4], H[rnd[i] & 15], 0, 0 }; if (i == 3 || i == 5 || i == 7 || i == 9) t[2] = '-'; add(t); }
    add(WSD_B);
    return k;
}
inline bool wsdComputer(const u8* d, int n) {                            // на вопрос отвечают и принтеры, они не нужны
    static const char W[] = "Computer";
    for (int i = 0; i + 8 <= n; ++i) if (!memcmp(d + i, W, 8)) return true;
    return false;
}
}
