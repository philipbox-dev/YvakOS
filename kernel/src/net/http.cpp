// ЫвакОС - HTTP/1.1-клиент: GET/POST, редиректы, chunked, gzip/deflate, куки.
#include "../version.hpp"
#include "http.hpp"
#include "net.hpp"
#include "tls.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"
#include "../ui/image.hpp"

namespace yvak::net::http {

char g_ua[256] = "Mozilla/5.0 (YvakOS " YVAK_VERSION "; x86_64) YvakBrowser/" YVAK_VERSION;

namespace {
using yvak::u8;
using yvak::u16;
using yvak::u32;
using yvak::u64;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int n = (int)strlen(d); scopy(d + n, s, cap - n); }
char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
bool startsCi(const char* s, const char* p) { for (; *p; ++s, ++p) if (lower(*s) != lower(*p)) return false; return true; }
bool eqCi(const char* a, const char* b) { for (; *a && *b; ++a, ++b) if (lower(*a) != lower(*b)) return false; return *a == *b; }

struct Conn {
    int sock = -1;
    tls::Session* tls = nullptr;

    u8 buf[16384];
    int bpos = 0, blen = 0;
    bool eof = false;
};

int connRaw(Conn& c, void* b, int cap) {
    if (c.tls) return tls::read(c.tls, b, cap, 20000);
    return tcpRecv(c.sock, b, cap, 20000);
}
bool fill(Conn& c) {
    if (c.eof) return false;
    if (c.bpos < c.blen) return true;
    int n = connRaw(c, c.buf, sizeof(c.buf));
    if (n <= 0) { c.eof = true; return false; }
    c.bpos = 0; c.blen = n;
    return true;
}
int readSome(Conn& c, u8* out, int cap) {
    if (!fill(c)) return 0;
    int n = c.blen - c.bpos < cap ? c.blen - c.bpos : cap;
    memcpy(out, c.buf + c.bpos, (usize)n);
    c.bpos += n;
    return n;
}

bool readLine(Conn& c, char* out, int cap) {
    int o = 0;
    for (;;) {
        if (!fill(c)) { out[o] = 0; return o > 0; }
        char ch = (char)c.buf[c.bpos++];
        if (ch == '\n') break;
        if (ch != '\r' && o < cap - 1) out[o++] = ch;
    }
    out[o] = 0;
    return true;
}
bool writeAll(Conn& c, const char* d, int n) {
    if (c.tls) return tls::write(c.tls, d, n) == n;
    return tcpSend(c.sock, d, n) == n;
}
void closeConn(Conn& c) {
    if (c.tls) tls::close(c.tls);
    else if (c.sock >= 0) tcpClose(c.sock);
    c.tls = nullptr; c.sock = -1;
}

struct Cookie { char domain[128]; char name[64]; char value[512]; bool used, secure, hidden; };
Cookie g_cookies[64];

bool domainMatch(const char* host, const char* dom) {
    int hl = (int)strlen(host), dl = (int)strlen(dom);
    if (dl > hl) return false;
    if (!eqCi(host + hl - dl, dom)) return false;
    return hl == dl || host[hl - dl - 1] == '.';
}

// secure - ответ пришёл по HTTPS: только такой сайт может ставить и менять куки с пометкой Secure.
void setCookie(const char* host, const char* v, bool secure) {
    char name[64] = {}, val[512] = {}, dom[128] = {};
    const char* eq = v; while (*eq && *eq != '=' && *eq != ';') ++eq;
    if (*eq != '=') return;
    int nl = (int)(eq - v); if (nl > 63) nl = 63;
    memcpy(name, v, (usize)nl); name[nl] = 0;
    const char* p = eq + 1; int vl = 0;
    while (*p && *p != ';' && vl < 511) val[vl++] = *p++;
    val[vl] = 0;
    scopy(dom, host, sizeof(dom));
    bool only = false, hidden = false;
    while (*p) {
        while (*p == ';' || *p == ' ') ++p;
        if (startsCi(p, "domain=")) {
            p += 7; if (*p == '.') ++p;
            int k = 0; while (*p && *p != ';' && k < 127) dom[k++] = *p++;
            dom[k] = 0;
        } else if (startsCi(p, "secure") && (!p[6] || p[6] == ';' || p[6] == ' ')) { only = true; p += 6; }
        else if (startsCi(p, "httponly")) { hidden = true; p += 8; }
        else while (*p && *p != ';') ++p;
    }
    // Чужой домен или целая зона (.ru) - не принимаем: сайт подсовывал бы куки другим.
    bool dot = false;
    for (const char* q = dom; *q; ++q) if (*q == '.') dot = true;
    if (!eqCi(dom, host) && (!dot || !domainMatch(host, dom))) return;
    if (only && !secure) return;
    Cookie* slot = nullptr;
    for (auto& c : g_cookies) if (c.used && eqCi(c.domain, dom) && !strcmp(c.name, name)) slot = &c;
    if (!slot) for (auto& c : g_cookies) if (!c.used) { slot = &c; break; }
    if (!slot) slot = &g_cookies[0];
    if (slot->used && slot->secure && !secure && eqCi(slot->domain, dom) && !strcmp(slot->name, name)) return;
    slot->used = true;
    slot->secure = only;
    slot->hidden = hidden;
    scopy(slot->domain, dom, sizeof(slot->domain));
    scopy(slot->name, name, sizeof(slot->name));
    scopy(slot->value, val, sizeof(slot->value));
}

void cookieHeader(const char* host, char* out, int cap, bool secure, bool script = false) {
    out[0] = 0;
    for (auto& c : g_cookies) {
        if (!c.used || (c.secure && !secure) || (script && c.hidden) || !domainMatch(host, c.domain)) continue;
        if (!out[0]) scat(out, "Cookie: ", cap); else scat(out, "; ", cap);
        scat(out, c.name, cap); scat(out, "=", cap); scat(out, c.value, cap);
    }
    if (out[0]) scat(out, "\r\n", cap);
}

struct Body {
    u8* d = nullptr; u64 n = 0, cap = 0, max = 0;
    bool add(const u8* p, u64 k) {
        if (n + k > max) return false;
        if (n + k > cap) {
            u64 nc = cap ? cap * 2 : 65536;
            while (nc < n + k) nc *= 2;
            u8* nd = static_cast<u8*>(heap::kmalloc(nc + 1));
            if (!nd) return false;
            if (d) { memcpy(nd, d, n); heap::kfree(d); }
            d = nd; cap = nc;
        }
        memcpy(d + n, p, k); n += k;
        return true;
    }
};

bool decompress(Body& b, bool gzip) {
    const u8* s = b.d; u64 n = b.n;
    u64 outCap = 0;
    const u8* deflate = s; u64 dn = n;
    if (gzip) {
        if (n < 18 || s[0] != 0x1F || s[1] != 0x8B || s[2] != 8) return false;
        u8 flg = s[3]; u64 o = 10;
        if (flg & 4) { if (o + 2 > n) return false; o += 2 + (u64)(s[o] | (s[o + 1] << 8)); }
        if (flg & 8) { while (o < n && s[o]) ++o; ++o; }
        if (flg & 16) { while (o < n && s[o]) ++o; ++o; }
        if (flg & 2) o += 2;
        if (o >= n) return false;
        deflate = s + o; dn = n - o;
        outCap = (u64)s[n - 4] | ((u64)s[n - 3] << 8) | ((u64)s[n - 2] << 16) | ((u64)s[n - 1] << 24);
    }
    for (int attempt = 0; attempt < 6; ++attempt) {
        u64 cap = outCap && attempt == 0 ? outCap + 16 : (n * 8 << attempt) + 4096;
        if (cap > b.max) cap = b.max;
        u8* out = static_cast<u8*>(heap::kmalloc(cap + 1));
        if (!out) return false;
        u64 got = 0;
        bool ok;
        if (gzip) ok = ui::inflateRaw(deflate, dn, out, cap, got);
        else {
            ok = ui::inflateZlib(s, n, out, cap, got);
            if (!ok) ok = ui::inflateRaw(s, n, out, cap, got);
        }
        if (ok) { heap::kfree(b.d); b.d = out; b.n = got; b.cap = cap; return true; }
        heap::kfree(out);
        if (cap >= b.max) return false;
    }
    return false;
}

bool once(const char* url, Response& r, const Options& o, char* redirect, int redirCap) {
    redirect[0] = 0;
    Url u;
    if (!parseUrl(url, u)) { scopy(r.error, "непонятный адрес", sizeof(r.error)); return false; }
    if (u.secure && !tls::available()) { scopy(r.error, "HTTPS пока не поддерживается", sizeof(r.error)); return false; }
    u32 ip;
    if (!resolve(u.host, ip)) { scopy(r.error, "не найден сервер: ", sizeof(r.error)); scat(r.error, lastError(), sizeof(r.error)); return false; }
    if (o.noLocal && (ip >> 24) == 127) { scopy(r.error, "страница из сети не может обращаться к этому компьютеру", sizeof(r.error)); return false; }
    Conn* c = static_cast<Conn*>(heap::kmalloc(sizeof(Conn)));
    if (!c) { scopy(r.error, "нет памяти", sizeof(r.error)); return false; }
    *c = Conn{};
    c->sock = o.direct ? tcpConnectDirect(ip, u.port) : tcpConnect(ip, u.port);
    if (c->sock < 0) { scopy(r.error, "не удалось соединиться: ", sizeof(r.error)); scat(r.error, lastError(), sizeof(r.error)); heap::kfree(c); return false; }
    if (u.secure) {
        char err[128] = {};
        bool again = false;
        c->tls = tls::open(c->sock, u.host, err, sizeof(err), &again);
        // Обрыв на рукопожатии бывает случайным (перегруженный сервер, прокси, фильтр,
        // который пропускает не каждое соединение): как другие браузеры, пробуем ещё раз.
        if (!c->tls && again) {
            tcpClose(c->sock);
            c->sock = o.direct ? tcpConnectDirect(ip, u.port) : tcpConnect(ip, u.port);
            if (c->sock >= 0) c->tls = tls::open(c->sock, u.host, err, sizeof(err), nullptr);
            if (c->tls) klog::f("http: %s - рукопожатие прошло со второй попытки\n", u.host);
        }
        if (!c->tls) { scopy(r.error, "TLS: ", sizeof(r.error)); scat(r.error, err, sizeof(r.error)); if (c->sock >= 0) tcpClose(c->sock); heap::kfree(c); return false; }
    }

    char* req = static_cast<char*>(heap::kmalloc(8192));
    req[0] = 0;
    // С телом и без своего метода - POST; PUT и PATCH (clash_api VPN) шлют тело как есть.
    scat(req, o.postData && !strcmp(o.method, "GET") ? "POST" : o.method, 8192); scat(req, " ", 8192);
    scat(req, u.path, 8192);
    scat(req, " HTTP/1.1\r\nHost: ", 8192); scat(req, u.host, 8192);
    if ((u.secure && u.port != 443) || (!u.secure && u.port != 80)) {
        char pb[8]; int k = 0; u16 p = u.port; char t[8]; int m = 0;
        do { t[m++] = (char)('0' + p % 10); p /= 10; } while (p);
        pb[k++] = ':'; while (m) pb[k++] = t[--m]; pb[k] = 0;
        scat(req, pb, 8192);
    }
    scat(req, "\r\nUser-Agent: ", 8192); scat(req, o.userAgent ? o.userAgent : g_ua, 8192); scat(req, "\r\nAccept: ", 8192);
    scat(req, o.accept, 8192);
    scat(req, "\r\nAccept-Language: ru,en;q=0.7\r\nAccept-Encoding: gzip, deflate\r\nConnection: close\r\n", 8192);
    char ck[2048]; cookieHeader(u.host, ck, sizeof(ck), u.secure); scat(req, ck, 8192);
    if (o.headers && strlen(o.headers) < 4096) scat(req, o.headers, 8192);
    if (o.postData) {
        scat(req, "Content-Type: ", 8192); scat(req, o.postType, 8192);
        scat(req, "\r\nContent-Length: ", 8192);
        char nb[16]; u64 v = strlen(o.postData); int k = 0; char t[16]; int m = 0;
        do { t[m++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (m) nb[k++] = t[--m]; nb[k] = 0;
        scat(req, nb, 8192); scat(req, "\r\n", 8192);
    }
    scat(req, "\r\n", 8192);
    bool ok = writeAll(*c, req, (int)strlen(req));
    if (ok && o.postData) ok = writeAll(*c, o.postData, (int)strlen(o.postData));
    heap::kfree(req);
    if (!ok) { scopy(r.error, "не отправился запрос", sizeof(r.error)); closeConn(*c); heap::kfree(c); return false; }

    char line[4096];
    if (!readLine(*c, line, sizeof(line)) || !startsCi(line, "HTTP/")) {
        scopy(r.error, "сервер ответил не по-HTTP", sizeof(r.error)); closeConn(*c); heap::kfree(c); return false;
    }
    const char* sp = line; while (*sp && *sp != ' ') ++sp;
    r.status = 0; while (*sp == ' ') ++sp;
    while (*sp >= '0' && *sp <= '9') r.status = r.status * 10 + (*sp++ - '0');
    bool chunked = false, gzip = false, deflate = false;
    i64 clen = -1;
    for (int lines = 0; lines < 1000; ++lines) {
        if (!readLine(*c, line, sizeof(line))) break;
        if (!line[0]) break;
        char* colon = line; while (*colon && *colon != ':') ++colon;
        if (!*colon) continue;
        *colon = 0;
        const char* v = colon + 1; while (*v == ' ' || *v == '\t') ++v;
        if (eqCi(line, "content-length")) { clen = 0; while (*v >= '0' && *v <= '9') clen = clen * 10 + (*v++ - '0'); }
        else if (eqCi(line, "transfer-encoding")) { if (startsCi(v, "chunked")) chunked = true; }
        else if (eqCi(line, "content-encoding")) { if (startsCi(v, "gzip") || startsCi(v, "x-gzip")) gzip = true; else if (startsCi(v, "deflate")) deflate = true; }
        else if (eqCi(line, "location")) scopy(r.location, v, sizeof(r.location));
        else if (eqCi(line, "content-type")) {
            scopy(r.contentType, v, sizeof(r.contentType));
            for (const char* q = v; *q; ++q) if (startsCi(q, "charset=")) {
                q += 8; if (*q == '"') ++q;
                int k = 0; while (*q && *q != ';' && *q != '"' && k < 31) r.charset[k++] = lower(*q++);
                r.charset[k] = 0; break;
            }
            for (char* q = r.contentType; *q; ++q) if (*q == ';') { *q = 0; break; }
        }
        else if (eqCi(line, "set-cookie")) setCookie(u.host, v, u.secure);
        if (o.wantHeader && eqCi(line, o.wantHeader)) scopy(r.header, v, sizeof(r.header));
    }
    if ((r.status == 301 || r.status == 302 || r.status == 303 || r.status == 307 || r.status == 308) && r.location[0]) {
        resolveUrl(url, r.location, redirect, redirCap);
        closeConn(*c); heap::kfree(c);
        return true;
    }

    Body b; b.max = o.maxBody;
    r.total = clen > 0 ? (u64)clen : 0;
    u8* tmp = static_cast<u8*>(heap::kmalloc(16384));
    bool good = true;
    if (chunked) {
        for (;;) {
            if (!readLine(*c, line, sizeof(line))) { good = false; break; }
            u64 sz = 0; bool any = false;
            for (const char* q = line; *q; ++q) {
                int dv = (*q >= '0' && *q <= '9') ? *q - '0' : (lower(*q) >= 'a' && lower(*q) <= 'f') ? lower(*q) - 'a' + 10 : -1;
                if (dv < 0) break;
                sz = sz * 16 + (u64)dv; any = true;
            }
            if (!any) { good = false; break; }
            if (!sz) break;
            while (sz) {
                int n = readSome(*c, tmp, sz < 16384 ? (int)sz : 16384);
                if (n <= 0) { good = false; break; }
                if (!b.add(tmp, (u64)n)) { good = false; break; }
                sz -= (u64)n;
                if (o.progress && !o.progress(o.ctx, b.n, r.total)) { good = false; scopy(r.error, "прервано", sizeof(r.error)); break; }
            }
            if (!good) break;
            readLine(*c, line, sizeof(line));
        }
    } else {
        u64 left = clen >= 0 ? (u64)clen : ~0ull;
        while (left) {
            int n = readSome(*c, tmp, left < 16384 ? (int)left : 16384);
            if (n <= 0) { if (clen >= 0) good = false; break; }
            if (!b.add(tmp, (u64)n)) { good = false; scopy(r.error, "слишком большой ответ", sizeof(r.error)); break; }
            left -= (u64)n;
            if (o.progress && !o.progress(o.ctx, b.n, r.total)) { good = false; scopy(r.error, "прервано", sizeof(r.error)); break; }
        }
    }
    heap::kfree(tmp);
    closeConn(*c);
    heap::kfree(c);
    if (!good && !r.error[0]) scopy(r.error, "соединение оборвалось", sizeof(r.error));
    if ((gzip || deflate) && b.n && !decompress(b, gzip)) {
        if (good) scopy(r.error, "не распаковалось (gzip)", sizeof(r.error));
        good = false;
    }
    r.body = b.d; r.len = b.n;
    if (r.body) r.body[r.len] = 0;
    return good;
}
}

bool parseUrl(const char* s, Url& u) {
    u = Url{};
    while (*s == ' ') ++s;
    if (startsCi(s, "https://")) { u.secure = true; u.port = 443; s += 8; }
    else if (startsCi(s, "http://")) { s += 7; }
    int k = 0;
    while (*s && *s != '/' && *s != ':' && *s != '?' && *s != '#' && k < 255) u.host[k++] = lower(*s++);
    u.host[k] = 0;
    if (!k) return false;
    if (*s == ':') {
        ++s; u32 p = 0;
        while (*s >= '0' && *s <= '9') p = p * 10 + (u32)(*s++ - '0');
        if (!p || p > 65535) return false;
        u.port = (u16)p;
    }
    k = 0;
    if (*s != '/') u.path[k++] = '/';
    while (*s && *s != '#' && k < 2046) {
        unsigned char ch = (unsigned char)*s++;
        if (ch == ' ') { if (k + 3 < 2046) { u.path[k++] = '%'; u.path[k++] = '2'; u.path[k++] = '0'; } }
        else if (ch >= 0x80) {
            const char* h = "0123456789ABCDEF";
            if (k + 3 < 2046) { u.path[k++] = '%'; u.path[k++] = h[ch >> 4]; u.path[k++] = h[ch & 15]; }
        } else u.path[k++] = (char)ch;
    }
    u.path[k] = 0;
    return true;
}

void resolveUrl(const char* base, const char* ref, char* out, int cap) {
    while (*ref == ' ') ++ref;
    if (startsCi(ref, "http://") || startsCi(ref, "https://")) { scopy(out, ref, cap); return; }
    if (ref[0] == '/' && ref[1] == '/') {
        scopy(out, startsCi(base, "https:") ? "https:" : "http:", cap);
        scat(out, ref, cap);
        return;
    }

    const char* p = base;
    const char* hostStart = p;
    if (startsCi(p, "https://")) hostStart = p + 8; else if (startsCi(p, "http://")) hostStart = p + 7;
    const char* pathStart = hostStart; while (*pathStart && *pathStart != '/' && *pathStart != '?' && *pathStart != '#') ++pathStart;
    int originLen = (int)(pathStart - base);
    if (originLen >= cap) originLen = cap - 1;
    char tmp[4096];
    if (ref[0] == '#') {
        int l = 0; for (const char* q = base; *q && *q != '#' && l < 4000; ++q) tmp[l++] = *q;
        tmp[l] = 0; scat(tmp, ref, sizeof(tmp)); scopy(out, tmp, cap); return;
    }
    if (ref[0] == '?') {
        int l = 0; for (const char* q = base; *q && *q != '?' && *q != '#' && l < 4000; ++q) tmp[l++] = *q;
        tmp[l] = 0; scat(tmp, ref, sizeof(tmp)); scopy(out, tmp, cap); return;
    }

    char path[4096];
    if (ref[0] == '/') scopy(path, ref, sizeof(path));
    else {
        int l = 0;
        const char* q = pathStart;
        const char* lastSlash = nullptr;
        for (const char* x = q; *x && *x != '?' && *x != '#'; ++x) if (*x == '/') lastSlash = x;
        if (lastSlash) for (const char* x = q; x <= lastSlash && l < 4000; ++x) path[l++] = *x;
        else path[l++] = '/';
        path[l] = 0;
        scat(path, ref, sizeof(path));
    }

    char norm[4096]; int n = 0;
    const char* s = path;
    const char* qmark = s; while (*qmark && *qmark != '?' && *qmark != '#') ++qmark;
    while (s < qmark) {
        if (*s == '/') {
            const char* seg = s + 1;
            const char* e = seg; while (e < qmark && *e != '/') ++e;
            int sl = (int)(e - seg);
            if (sl == 1 && seg[0] == '.') { s = e; if (s >= qmark) norm[n++] = '/'; continue; }
            if (sl == 2 && seg[0] == '.' && seg[1] == '.') {
                while (n > 0 && norm[n - 1] != '/') --n;
                if (n > 0) --n;
                s = e; if (s >= qmark) norm[n++] = '/';
                continue;
            }
            norm[n++] = '/';
            for (int i = 0; i < sl && n < 4000; ++i) norm[n++] = seg[i];
            s = e;
        } else norm[n++] = *s++;
        if (n >= 4000) break;
    }
    if (!n) norm[n++] = '/';
    norm[n] = 0;
    scat(norm, qmark, sizeof(norm));
    int l = 0;
    for (int i = 0; i < originLen && l < (int)sizeof(tmp) - 1; ++i) tmp[l++] = base[i];
    tmp[l] = 0;
    scat(tmp, norm, sizeof(tmp));
    scopy(out, tmp, cap);
}

bool get(const char* url, Response& r, const Options& o) {
    r = Response{};
    char cur[2048], next[2048];
    scopy(cur, url, sizeof(cur));
    if (!startsCi(cur, "http://") && !startsCi(cur, "https://")) {
        char t[2048]; scopy(t, "http://", sizeof(t)); scat(t, cur, sizeof(t)); scopy(cur, t, sizeof(cur));
    }
    for (int hop = 0; hop <= o.maxRedirects; ++hop) {
        free(r);
        r.status = 0; r.location[0] = 0; r.error[0] = 0; r.contentType[0] = 0; r.charset[0] = 0;
        scopy(r.finalUrl, cur, sizeof(r.finalUrl));
        if (!o.quiet) klog::f("http: %s\n", cur);
        bool ok = once(cur, r, o, next, sizeof(next));
        if (!ok) return false;
        if (!next[0]) return true;
        // На другой сайт свои заголовки не несём: в них бывает ключ входа.
        Url from, to;
        bool same = parseUrl(cur, from) && parseUrl(next, to) && eqCi(from.host, to.host) && from.port == to.port && from.secure == to.secure;
        scopy(cur, next, sizeof(cur));
        bool range = o.headers && startsCi(o.headers, "Range:");
        if (o.postData || (o.headers && !same && !range)) {
            Options o2 = o;
            o2.postData = nullptr;
            if (!same && !range) o2.headers = nullptr;
            o2.maxRedirects = o.maxRedirects - hop - 1;
            if (o2.maxRedirects < 0) break;
            return get(cur, r, o2);
        }
    }
    scopy(r.error, "слишком много перенаправлений", sizeof(r.error));
    return false;
}

void free(Response& r) {
    if (r.body) heap::kfree(r.body);
    r.body = nullptr; r.len = 0;
}

const char* userAgent() { return g_ua; }
void setUserAgent(const char* ua) { int k = 0; for (; ua[k] && k < 255; ++k) g_ua[k] = ua[k]; g_ua[k] = 0; }

void cookieString(const char* host, char* out, int cap, bool secure) {
    char h[2048]; cookieHeader(host, h, sizeof(h), secure, true);
    const char* p = h; if (!strncmp(p, "Cookie: ", 8)) p += 8;
    int k = 0;
    for (; p[k] && p[k] != '\r' && p[k] != '\n' && k < cap - 1; ++k) out[k] = p[k];
    out[k] = 0;
}
void cookieSet(const char* host, const char* v, bool secure) {
    // Скрипт не может поменять куку, которую ему не показывают (HttpOnly).
    int n = 0;
    while (v[n] && v[n] != '=' && v[n] != ';') ++n;
    for (auto& c : g_cookies) if (c.used && c.hidden && domainMatch(host, c.domain) && (int)strlen(c.name) == n && !strncmp(c.name, v, (usize)n)) return;
    setCookie(host, v, secure);
}

void cookiesClear() { for (auto& c : g_cookies) c.used = false; }
}
