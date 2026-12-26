// ЫвакОС - разбор подписки VPN: base64 или открытый текст, по ссылке на строку.
// Понимает vless:// (REALITY, TLS, без шифрования; tcp, ws, grpc, httpupgrade) и
// hysteria2:// (hy2://). Остальные схемы считаются, но пропускаются.
// Без ядра и памяти: тест tests/test_vpn_sub.cpp.
#pragma once
#include "../types.h"

namespace yvak::vpn {
constexpr int STR = 128, LONG_STR = 256;

enum Proto : yvak::u8 { P_NONE, P_VLESS, P_HY2 };
enum Security : yvak::u8 { S_NONE, S_TLS, S_REALITY };
enum Transport : yvak::u8 { T_TCP, T_WS, T_GRPC, T_HTTPUPGRADE, T_UNSUPPORTED };

struct Server {
    Proto proto = P_NONE;
    char name[STR] = {};
    char host[STR] = {};
    yvak::u16 port = 0;
    char secret[STR] = {};        // uuid у VLESS, пароль у Hysteria2
    // TLS и REALITY
    Security security = S_NONE;
    char sni[STR] = {};
    char fingerprint[32] = {};
    char alpn[64] = {};
    bool insecure = false;
    char publicKey[64] = {};
    char shortId[32] = {};
    // VLESS
    char flow[32] = {};
    Transport transport = T_TCP;
    char path[LONG_STR] = {};     // ws, httpupgrade: путь; grpc: serviceName
    char hostHeader[STR] = {};
    // Hysteria2
    char obfsPassword[STR] = {};  // salamander
    char ports[64] = {};          // прыжки по портам: "20000-30000" или "443,8443"
};

namespace detail {
inline bool startsWith(const char* s, const char* p) {
    while (*p) if (*s++ != *p++) return false;
    return true;
}

inline int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Копия [b, e) с раскрытием %XX и "+" как пробел (во фрагменте имени так тоже бывает).
inline void decodeInto(char* out, int cap, const char* b, const char* e, bool plusIsSpace) {
    int k = 0;
    for (const char* p = b; p < e && k < cap - 1; ++p) {
        if (*p == '%' && p + 2 < e && hexVal(p[1]) >= 0 && hexVal(p[2]) >= 0) {
            out[k++] = (char)(hexVal(p[1]) * 16 + hexVal(p[2]));
            p += 2;
        } else out[k++] = plusIsSpace && *p == '+' ? ' ' : *p;
    }
    out[k] = 0;
}

inline bool eq(const char* b, const char* e, const char* s) {
    for (; b < e; ++b, ++s) if (*b != *s) return false;
    return !*s;
}

// Значение параметра запроса name из [q, e), раскрытое. false - нет такого.
inline bool param(const char* q, const char* e, const char* name, char* out, int cap) {
    for (const char* p = q; p < e;) {
        const char* amp = p;
        while (amp < e && *amp != '&') ++amp;
        const char* eqs = p;
        while (eqs < amp && *eqs != '=') ++eqs;
        if (eq(p, eqs, name)) {
            decodeInto(out, cap, eqs < amp ? eqs + 1 : amp, amp, false);
            return true;
        }
        p = amp < e ? amp + 1 : e;
    }
    return false;
}

inline bool isTrue(const char* v) { return v[0] == '1' || v[0] == 't' || v[0] == 'T'; }

inline void copy(char* out, int cap, const char* s) {
    int k = 0;
    while (s && s[k] && k < cap - 1) { out[k] = s[k]; ++k; }
    out[k] = 0;
}

inline bool parsePort(const char* b, const char* e, yvak::u16& port) {
    yvak::u32 v = 0;
    if (b >= e) return false;
    for (const char* p = b; p < e; ++p) {
        if (*p < '0' || *p > '9') return false;
        v = v * 10 + (yvak::u32)(*p - '0');
        if (v > 65535) return false;
    }
    port = (yvak::u16)v;
    return v != 0;
}

// Общая часть: схема://секрет@хост:порт[/]?запрос#имя.
inline bool parseAuthority(const char* s, const char* e, Server& out, const char*& query, const char*& queryEnd) {
    const char* hash = s;
    while (hash < e && *hash != '#') ++hash;
    if (hash < e) decodeInto(out.name, STR, hash + 1, e, true);
    const char* q = s;
    while (q < hash && *q != '?') ++q;
    query = q < hash ? q + 1 : hash;
    queryEnd = hash;
    const char* at = q;
    while (at > s && at[-1] != '@') --at;
    if (at == s) return false;
    decodeInto(out.secret, STR, s, at - 1, false);
    const char* hostEnd = q;
    if (hostEnd > at && hostEnd[-1] == '/') --hostEnd;
    const char* colon = hostEnd;
    if (*at == '[') {                         // IPv6: [::1]:443
        const char* close = at;
        while (close < hostEnd && *close != ']') ++close;
        if (close >= hostEnd || close + 1 >= hostEnd || close[1] != ':') return false;
        decodeInto(out.host, STR, at + 1, close, false);
        colon = close + 1;
    } else {
        while (colon > at && *colon != ':') --colon;
        if (colon == at) return false;
        decodeInto(out.host, STR, at, colon, false);
    }
    return out.host[0] && parsePort(colon + 1, hostEnd, out.port);
}

inline void parseTls(const char* q, const char* e, Server& s) {
    char v[STR];
    param(q, e, "sni", s.sni, STR) || param(q, e, "peer", s.sni, STR);
    param(q, e, "fp", s.fingerprint, sizeof s.fingerprint);
    param(q, e, "alpn", s.alpn, sizeof s.alpn);
    if ((param(q, e, "allowInsecure", v, STR) || param(q, e, "insecure", v, STR)) && isTrue(v)) s.insecure = true;
}

inline bool parseVless(const char* b, const char* e, Server& s) {
    s.proto = P_VLESS;
    const char *q, *qe;
    if (!parseAuthority(b, e, s, q, qe) || !s.secret[0]) return false;
    char v[STR];
    if (param(q, qe, "security", v, STR)) {
        if (eq(v, v + 7, "reality") && !v[7]) s.security = S_REALITY;
        else if (v[0] == 't' && v[1] == 'l' && v[2] == 's' && !v[3]) s.security = S_TLS;
    }
    if (s.security != S_NONE) parseTls(q, qe, s);
    if (s.security == S_REALITY) {
        param(q, qe, "pbk", s.publicKey, sizeof s.publicKey);
        param(q, qe, "sid", s.shortId, sizeof s.shortId);
        if (!s.publicKey[0]) return false;
    }
    param(q, qe, "flow", s.flow, sizeof s.flow);
    char type[32] = "tcp";
    param(q, qe, "type", type, sizeof type);
    auto is = [&](const char* t) { int i = 0; while (t[i] && type[i] == t[i]) ++i; return !t[i] && !type[i]; };
    if (is("tcp") || is("raw")) s.transport = T_TCP;
    else if (is("ws")) s.transport = T_WS;
    else if (is("grpc")) s.transport = T_GRPC;
    else if (is("httpupgrade")) s.transport = T_HTTPUPGRADE;
    else s.transport = T_UNSUPPORTED;            // xhttp, kcp, quic: sing-box их не знает
    if (s.transport == T_GRPC) param(q, qe, "serviceName", s.path, LONG_STR);
    else param(q, qe, "path", s.path, LONG_STR);
    param(q, qe, "host", s.hostHeader, STR);
    return s.transport != T_UNSUPPORTED;
}

inline bool parseHy2(const char* b, const char* e, Server& s) {
    s.proto = P_HY2;
    s.security = S_TLS;
    const char *q, *qe;
    if (!parseAuthority(b, e, s, q, qe)) return false;
    parseTls(q, qe, s);
    char v[STR];
    if (param(q, qe, "obfs", v, STR) && v[0] == 's') param(q, qe, "obfs-password", s.obfsPassword, STR);
    param(q, qe, "mport", s.ports, sizeof s.ports);
    return true;
}

// base64 (обычный и для URL, с "=" и без). Пробелы и переводы строк пропускаются.
// Возвращает длину, -1 - это не base64.
inline int base64(const char* in, int n, char* out, int cap) {
    yvak::u32 acc = 0;
    int bits = 0, k = 0, used = 0;
    for (int i = 0; i < n; ++i) {
        char c = in[i];
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+' || c == '-') v = 62;
        else if (c == '/' || c == '_') v = 63;
        else if (c == '=' || c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
        else return -1;
        ++used;
        acc = acc << 6 | (yvak::u32)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (k >= cap - 1) return -1;
            out[k++] = (char)(acc >> bits);
        }
    }
    if (!used) return -1;
    out[k] = 0;
    return k;
}
}

// Одна строка-ссылка. false - не наша схема или битая ссылка.
inline bool parseLink(const char* b, const char* e, Server& s) {
    using namespace detail;
    s = Server{};
    while (b < e && (*b == ' ' || *b == '\t' || *b == '\r')) ++b;
    while (e > b && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) --e;
    if (e - b > 8 && startsWith(b, "vless://")) return parseVless(b + 8, e, s);
    if (e - b > 12 && startsWith(b, "hysteria2://")) return parseHy2(b + 12, e, s);
    if (e - b > 6 && startsWith(b, "hy2://")) return parseHy2(b + 6, e, s);
    return false;
}

struct ParseResult {
    int servers = 0;       // сколько разобрано в out
    int skipped = 0;       // ссылки других видов и битые
    bool wasBase64 = false;
};

// Тело подписки целиком. scratch - место под раскрытый base64 (не меньше n).
inline ParseResult parseSubscription(const char* body, int n, char* scratch, int scratchCap, Server* out, int cap) {
    ParseResult r;
    const char* text = body;
    int len = n;
    // Открытый текст начинается со схемы; иначе пробуем base64 целиком.
    bool plain = false;
    for (int i = 0; i + 3 < n; ++i) {
        if (body[i] == ':' && body[i + 1] == '/' && body[i + 2] == '/') { plain = true; break; }
        if (body[i] == '\n') break;
    }
    if (!plain) {
        int k = detail::base64(body, n, scratch, scratchCap);
        if (k > 0) { text = scratch; len = k; r.wasBase64 = true; }
    }
    for (int i = 0; i < len;) {
        int e = i;
        while (e < len && text[e] != '\n') ++e;
        if (e > i) {
            bool blank = true;
            for (int j = i; j < e; ++j) if (text[j] != ' ' && text[j] != '\r' && text[j] != '\t') { blank = false; break; }
            if (!blank) {
                if (r.servers < cap && parseLink(text + i, text + e, out[r.servers])) {
                    if (!out[r.servers].name[0]) detail::copy(out[r.servers].name, STR, out[r.servers].host);
                    ++r.servers;
                } else ++r.skipped;
            }
        }
        i = e + 1;
    }
    return r;
}
}
