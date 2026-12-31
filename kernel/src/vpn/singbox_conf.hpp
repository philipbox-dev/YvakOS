// ЫвакОС - конфиг sing-box из разобранных серверов. Вход redirect на 127.0.0.1 (туда
// ядро отправляет TCP, см. net::tcpSetRedirect), группа "Авто" (urltest) выбирает
// самый быстрый сервер, "Выбор" (selector) - ручной выбор через clash_api.
// Без ядра и памяти: тест tests/test_vpn_sub.cpp.
#pragma once
#include "sub_parse.hpp"

namespace yvak::vpn {
inline constexpr const char* TAG_SELECT = "Выбор";
inline constexpr const char* TAG_AUTO = "Авто";

struct ConfOptions {
    yvak::u16 redirectPort = 12345;
    yvak::u16 apiPort = 9090;
    const char* secret = nullptr;       // ключ к управлению: без него им командовала бы любая страница браузера
    const char* selected = nullptr;     // имя сервера или nullptr - "Авто"
    const char* cachePath = nullptr;    // файл кеша sing-box (запоминает выбор)
    const char* logLevel = "warn";      // info пишет строку на каждое соединение
};

namespace detail {
struct Json {
    char* out;
    int cap, len = 0;
    bool full = false;
    Json(char* o, int c) : out(o), cap(c) { if (cap > 0) out[0] = 0; }
    void raw(const char* s) {
        while (*s) {
            if (len >= cap - 1) { full = true; break; }
            out[len++] = *s++;
        }
        if (cap > 0) out[len] = 0;
    }
    void ch(char c) { char b[2] = { c, 0 }; raw(b); }
    void str(const char* s) {
        ch('"');
        for (; s && *s; ++s) {
            unsigned char c = (unsigned char)*s;
            if (c == '"' || c == '\\') { ch('\\'); ch((char)c); }
            else if (c == '\n') raw("\\n");
            else if (c == '\r') raw("\\r");
            else if (c == '\t') raw("\\t");
            else if (c < 0x20) { const char* h = "0123456789abcdef"; raw("\\u00"); ch(h[c >> 4]); ch(h[c & 15]); }
            else ch((char)c);
        }
        ch('"');
    }
    void num(yvak::u32 v) {
        char d[12];
        int n = 0;
        do { d[n++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (n) ch(d[--n]);
    }
    void key(const char* k) { str(k); ch(':'); }
    void kv(const char* k, const char* v) { key(k); str(v); }
    void kn(const char* k, yvak::u32 v) { key(k); num(v); }
    void kb(const char* k, bool v) { key(k); raw(v ? "true" : "false"); }
};

// "h2,http/1.1" -> ["h2","http/1.1"]
inline void list(Json& j, const char* csv) {
    j.ch('[');
    bool first = true;
    char item[64];
    for (const char* p = csv; *p;) {
        int k = 0;
        while (*p && *p != ',' && k < 63) item[k++] = *p++;
        while (*p && *p != ',') ++p;
        if (*p == ',') ++p;
        item[k] = 0;
        if (!k) continue;
        if (!first) j.ch(',');
        j.str(item);
        first = false;
    }
    j.ch(']');
}

inline void tls(Json& j, const Server& s) {
    j.key("tls");
    j.ch('{');
    j.kb("enabled", true);
    if (s.sni[0] || s.proto == P_HY2) { j.ch(','); j.kv("server_name", s.sni[0] ? s.sni : s.host); }
    if (s.insecure) { j.ch(','); j.kb("insecure", true); }
    if (s.alpn[0]) { j.ch(','); j.key("alpn"); list(j, s.alpn); }
    else if (s.proto == P_HY2) { j.raw(",\"alpn\":[\"h3\"]"); }
    // uTLS только поверх TCP; REALITY без него не работает.
    if (s.proto == P_VLESS && (s.fingerprint[0] || s.security == S_REALITY)) {
        j.raw(",\"utls\":{\"enabled\":true,");
        j.kv("fingerprint", s.fingerprint[0] ? s.fingerprint : "chrome");
        j.ch('}');
    }
    if (s.security == S_REALITY) {
        j.raw(",\"reality\":{\"enabled\":true,");
        j.kv("public_key", s.publicKey);
        j.ch(',');
        j.kv("short_id", s.shortId);
        j.ch('}');
    }
    j.ch('}');
}

inline void transport(Json& j, const Server& s) {
    if (s.transport == T_TCP) return;
    j.raw(",\"transport\":{");
    if (s.transport == T_GRPC) { j.kv("type", "grpc"); j.ch(','); j.kv("service_name", s.path); }
    else if (s.transport == T_HTTPUPGRADE) {
        j.kv("type", "httpupgrade");
        if (s.hostHeader[0]) { j.ch(','); j.kv("host", s.hostHeader); }
        j.ch(','); j.kv("path", s.path[0] ? s.path : "/");
    } else {
        // "?ed=2048" в пути у Xray - ранние данные в заголовке Sec-WebSocket-Protocol.
        char path[LONG_STR];
        yvak::u32 ed = 0;
        int k = 0;
        for (const char* p = s.path; *p && k < LONG_STR - 1; ++p) {
            if (p[0] == '?' && p[1] == 'e' && p[2] == 'd' && p[3] == '=') {
                for (const char* d = p + 4; *d >= '0' && *d <= '9'; ++d) ed = ed * 10 + (yvak::u32)(*d - '0');
                break;
            }
            path[k++] = *p;
        }
        path[k] = 0;
        j.kv("type", "ws");
        j.ch(','); j.kv("path", k ? path : "/");
        if (s.hostHeader[0]) { j.raw(",\"headers\":{"); j.kv("Host", s.hostHeader); j.ch('}'); }
        if (ed) { j.ch(','); j.kn("max_early_data", ed); j.ch(','); j.kv("early_data_header_name", "Sec-WebSocket-Protocol"); }
    }
    j.ch('}');
}

inline void outbound(Json& j, const Server& s, const char* tag) {
    j.ch('{');
    j.kv("type", s.proto == P_VLESS ? "vless" : "hysteria2");
    j.ch(','); j.kv("tag", tag);
    j.ch(','); j.kv("server", s.host);
    j.ch(','); j.kn("server_port", s.port);
    if (s.proto == P_VLESS) {
        j.ch(','); j.kv("uuid", s.secret);
        if (s.flow[0]) { j.ch(','); j.kv("flow", s.flow); }
        j.ch(','); j.kv("packet_encoding", "xudp");
        if (s.security != S_NONE) { j.ch(','); tls(j, s); }
        transport(j, s);
    } else {
        j.ch(','); j.kv("password", s.secret);
        if (s.ports[0]) {
            // "20000-30000,40000" -> ["20000:30000","40000:40000"]
            j.raw(",\"server_ports\":[");
            char part[32];
            bool first = true;
            for (const char* p = s.ports; *p;) {
                int k = 0;
                while (*p && *p != ',' && k < 31) { part[k++] = *p == '-' ? ':' : *p; ++p; }
                while (*p && *p != ',') ++p;
                if (*p == ',') ++p;
                part[k] = 0;
                if (!k) continue;
                bool range = false;
                for (int i = 0; i < k; ++i) range = range || part[i] == ':';
                if (!first) j.ch(',');
                if (range) j.str(part);
                else { j.ch('"'); j.raw(part); j.ch(':'); j.raw(part); j.ch('"'); }
                first = false;
            }
            j.ch(']');
        }
        if (s.obfsPassword[0]) { j.raw(",\"obfs\":{\"type\":\"salamander\","); j.kv("password", s.obfsPassword); j.ch('}'); }
        j.ch(','); tls(j, s);
    }
    j.ch('}');
}
}

// Имена серверов в подписке могут повторяться, а теги sing-box - нет: к повтору
// дописывается " (2)", " (3)". names - n строк по STR байт, их и надо показывать.
inline void uniqueNames(const Server* s, int n, char (*names)[STR]) {
    for (int i = 0; i < n; ++i) {
        detail::copy(names[i], STR, s[i].name);
        for (int copyNo = 2;; ++copyNo) {
            bool clash = false;
            for (int k = 0; k < i && !clash; ++k) {
                int c = 0;
                while (names[k][c] && names[k][c] == names[i][c]) ++c;
                clash = !names[k][c] && !names[i][c];
            }
            bool reserved = !names[i][0];
            static const char* const RESERVED[] = { TAG_SELECT, TAG_AUTO, "direct" };
            for (const char* t : RESERVED) {
                int c = 0;
                while (t[c] && names[i][c] == t[c]) ++c;
                reserved = reserved || (!t[c] && !names[i][c]);
            }
            if (!clash && !reserved) break;
            int k = 0;
            while (s[i].name[k] && k < STR - 12) { names[i][k] = s[i].name[k]; ++k; }
            const char* tail = " (";
            while (*tail) names[i][k++] = *tail++;
            char d[8];
            int dn = 0;
            for (int v = copyNo; v; v /= 10) d[dn++] = (char)('0' + v % 10);
            while (dn) names[i][k++] = d[--dn];
            names[i][k++] = ')';
            names[i][k] = 0;
        }
    }
}

// Длина конфига, -1 если не влез в cap.
inline int buildConfig(const Server* servers, int n, const char (*names)[STR], const ConfOptions& o, char* out, int cap) {
    using namespace detail;
    Json j(out, cap);
    j.raw("{\"log\":{");
    j.kv("level", o.logLevel);
    j.raw(",\"timestamp\":false},");
    j.raw("\"dns\":{\"servers\":[{\"type\":\"local\",\"tag\":\"local\"}]},");
    j.raw("\"inbounds\":[{\"type\":\"redirect\",\"tag\":\"in\",\"listen\":\"127.0.0.1\",");
    j.kn("listen_port", o.redirectPort);
    j.raw("}],\"outbounds\":[{\"type\":\"selector\",");
    j.kv("tag", TAG_SELECT);
    j.raw(",\"outbounds\":[");
    j.str(TAG_AUTO);
    for (int i = 0; i < n; ++i) { j.ch(','); j.str(names[i]); }
    j.raw("],");
    j.kv("default", o.selected && o.selected[0] ? o.selected : TAG_AUTO);
    j.raw(",\"interrupt_exist_connections\":true},{\"type\":\"urltest\",");
    j.kv("tag", TAG_AUTO);
    j.raw(",\"outbounds\":[");
    for (int i = 0; i < n; ++i) { if (i) j.ch(','); j.str(names[i]); }
    j.raw("],\"url\":\"https://www.gstatic.com/generate_204\",\"interval\":\"3m\",\"tolerance\":100}");
    for (int i = 0; i < n; ++i) { j.ch(','); outbound(j, servers[i], names[i]); }
    j.raw(",{\"type\":\"direct\",\"tag\":\"direct\"}],");
    // Узнать имя сайта из TLS и HTTP: тогда адрес разрешает сервер VPN, а не провайдер.
    j.raw("\"route\":{\"rules\":[{\"action\":\"sniff\"}],");
    j.kv("final", TAG_SELECT);
    j.raw(",\"default_domain_resolver\":\"local\"},");
    j.raw("\"experimental\":{\"clash_api\":{\"external_controller\":\"127.0.0.1:");
    j.num(o.apiPort);
    j.raw("\"");
    if (o.secret) { j.ch(','); j.kv("secret", o.secret); }
    j.ch('}');
    if (o.cachePath) { j.raw(",\"cache_file\":{\"enabled\":true,"); j.kv("path", o.cachePath); j.ch('}'); }
    j.raw("}}");
    return j.full ? -1 : j.len;
}
}
