// ЫвакОС - DNS-резолвер (только A-записи) с кэшем на TTL.
#include "internal.hpp"
#include "tls.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../sched/sched.hpp"

namespace yvak::net {
namespace {
struct CacheEntry { char name[128]; u32 ip; u64 expires; };
constexpr int CACHE_N = 48;
CacheEntry g_cache[CACHE_N];
int g_cacheNext = 0;

struct Query { bool active = false, done = false; u16 id = 0, port = 0; u32 ip = 0, server = 0; int rcode = 0; u32 ttl = 0; };
Query g_q;

bool eqNoCase(const char* a, const char* b) {
    for (; *a && *b; ++a, ++b) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return false;
    }
    return *a == *b;
}

int skipName(const u8* d, int len, int o) {
    for (int guard = 0; guard < 128 && o < len; ++guard) {
        u8 l = d[o];
        if (l == 0) return o + 1;
        if ((l & 0xC0) == 0xC0) return o + 2;
        o += 1 + l;
    }
    return -1;
}

// Разбор ответа: первая A-запись, код ответа и TTL. false - это не ответ на наш запрос.
bool parseAnswer(const u8* d, int len, u16 id, u32& ipOut, u32& ttlOut, int& rcode) {
    if (len < 12 || rd16(d) != id) return false;
    u16 flags = rd16(d + 2);
    if (!(flags & 0x8000)) return false;
    rcode = flags & 0xF;
    ipOut = 0; ttlOut = 0;
    int qd = rd16(d + 4), an = rd16(d + 6);
    int o = 12;
    for (int i = 0; i < qd && o >= 0; ++i) { o = skipName(d, len, o); if (o >= 0) o += 4; }
    for (int i = 0; i < an && o >= 0 && o + 10 <= len; ++i) {
        o = skipName(d, len, o);
        if (o < 0 || o + 10 > len) break;
        u16 type = rd16(d + o), cls = rd16(d + o + 2);
        u32 ttl = rd32(d + o + 4);
        u16 rdl = rd16(d + o + 8);
        o += 10;
        if (o + rdl > len) break;
        if (type == 1 && cls == 1 && rdl == 4) { ipOut = rd32(d + o); ttlOut = ttl; break; }
        o += rdl;
    }
    return true;
}

// При включённом VPN DNS провайдера не годится: он может не знать заблокированных
// сайтов или врать. Спрашиваю публичный DNS по TCP, а TCP к внешним адресам и так
// уходит в sing-box, то есть запрос идёт через VPN.
constexpr u32 VPN_DNS[2] = { 0x01010101, 0x08080808 };

bool resolveTcp(u32 server, u8* q, int qlen, u32& ip, u32& ttl, int& rcode, int timeoutMs) {
    int s = tcpConnect(server, 53, timeoutMs);
    if (s < 0) return false;
    u16 id = (u16)(nowMs() * 7919 + server);
    wr16(q, id);
    u8 msg[2 + 300];
    wr16(msg, (u16)qlen);
    memcpy(msg + 2, q, (usize)qlen);
    bool ok = tcpSend(s, msg, qlen + 2, timeoutMs) == qlen + 2;
    u8 resp[1024];
    int got = 0, need = -1;
    while (ok && (need < 0 || got < need + 2)) {
        int n = tcpRecv(s, resp + got, (int)sizeof(resp) - got, timeoutMs);
        if (n <= 0) { ok = false; break; }
        got += n;
        if (need < 0 && got >= 2) need = rd16(resp);
        if (need + 2 > (int)sizeof(resp)) { ok = false; break; }
    }
    tcpClose(s);
    return ok && parseAnswer(resp + 2, need, id, ip, ttl, rcode);
}

void remember(const char* host, u32 ip, u32 ttl) {
    CacheEntry& c = g_cache[g_cacheNext];
    g_cacheNext = (g_cacheNext + 1) % CACHE_N;
    int k = 0; for (; host[k] && k < 127; ++k) c.name[k] = host[k]; c.name[k] = 0;
    c.ip = ip;
    if (ttl < 30) ttl = 30;
    if (ttl > 3600) ttl = 3600;
    c.expires = nowMs() + (u64)ttl * 1000;
}
}

void dnsInput(u32 src, u16 dstPort, const u8* d, int len) {
    // Ответ только от того сервера, которого спрашивали: иначе любой в сети подсовывал адрес.
    if (!g_q.active || g_q.done || src != g_q.server || dstPort != g_q.port || len < 12 || rd16(d) != g_q.id) return;
    u16 flags = rd16(d + 2);
    if (!(flags & 0x8000)) return;
    g_q.rcode = flags & 0xF;
    int qd = rd16(d + 4), an = rd16(d + 6);
    int o = 12;
    for (int i = 0; i < qd && o >= 0; ++i) { o = skipName(d, len, o); if (o >= 0) o += 4; }
    for (int i = 0; i < an && o >= 0 && o + 10 <= len; ++i) {
        o = skipName(d, len, o);
        if (o < 0 || o + 10 > len) break;
        u16 type = rd16(d + o), cls = rd16(d + o + 2);
        u32 ttl = rd32(d + o + 4);
        u16 rdl = rd16(d + o + 8);
        o += 10;
        if (o + rdl > len) break;
        if (type == 1 && cls == 1 && rdl == 4) {
            g_q.ip = rd32(d + o);
            g_q.ttl = ttl;
            break;
        }
        o += rdl;
    }
    g_q.done = true;
}

bool resolve(const char* host, u32& ip, int timeoutMs, bool viaTcp) {
    if (parseIp(host, ip)) return true;
    if (eqNoCase(host, "localhost")) { ip = 0x7F000001; return true; }
    int hl = (int)strlen(host);
    if (hl == 0 || hl > 120) { setError("плохое имя"); return false; }

    g_lock.lock();
    u64 now = nowMs();
    for (auto& c : g_cache) if (!viaTcp && c.name[0] && c.expires > now && eqNoCase(c.name, host)) { ip = c.ip; g_lock.unlock(); return true; }
    Netif* nif = primary();
    u32 servers[2] = { nif ? nif->dns : 0, nif ? nif->dns2 : 0 };
    g_lock.unlock();
    if (!servers[0]) { setError("нет DNS-сервера (сеть не подключена)"); return false; }

    u8 q[300]; int o = 12;
    memset(q, 0, 12);
    q[2] = 0x01;
    wr16(q + 4, 1);
    const char* p = host;
    while (*p) {
        const char* dot = p;
        while (*dot && *dot != '.') ++dot;
        int l = (int)(dot - p);
        if (l == 0 || l > 63) { setError("плохое имя"); return false; }
        q[o++] = (u8)l;
        memcpy(q + o, p, (usize)l); o += l;
        p = *dot ? dot + 1 : dot;
    }
    q[o++] = 0;
    wr16(q + o, 1); wr16(q + o + 2, 1); o += 4;

    if (viaTcp || tcpRedirectPort()) {
        for (u32 server : VPN_DNS) {
            u32 got = 0, ttl = 0;
            int rc = 0;
            if (!resolveTcp(server, q, o, got, ttl, rc, timeoutMs / 2 > 2000 ? timeoutMs / 2 : 2000)) continue;
            if (got) { g_lock.lock(); remember(host, got, ttl); g_lock.unlock(); ip = got; return true; }
            setError(rc == 3 ? "такого имени нет" : "DNS не нашёл адрес");
            return false;
        }
        klog::f("dns: %s через VPN не ответил, спрашиваю DNS сети\n", host);
    }

    for (int attempt = 0; attempt < 4; ++attempt) {
        u32 server = servers[attempt & 1] ? servers[attempt & 1] : servers[0];
        g_lock.lock();
        g_q = Query{};
        g_q.active = true;
        // Номер и порт из настоящего генератора: от часов их угадывали вслепую.
        u16 rnd[2];
        tls::randomBytes(rnd, sizeof(rnd));
        g_q.id = rnd[0];
        g_q.port = (u16)(49152 + (rnd[1] & 0x3FFF));
        g_q.server = server;
        wr16(q, g_q.id);
        udpSend(server, g_q.port, 53, q, o);
        g_lock.unlock();
        u64 t0 = nowMs();
        int slice = timeoutMs / 4 > 500 ? timeoutMs / 4 : 500;
        while (nowMs() - t0 < (u64)slice && !g_q.done) sched::nap();
        g_lock.lock();
        bool done = g_q.done; u32 got = g_q.ip; int rc = g_q.rcode; u32 ttl = g_q.ttl;
        g_q.active = false;
        if (done && got) remember(host, got, ttl);
        g_lock.unlock();
        if (done) {
            if (got) { ip = got; return true; }
            setError(rc == 3 ? "такого имени нет" : "DNS не нашёл адрес");
            return false;
        }
    }
    setError("DNS-сервер не отвечает");
    return false;
}
}
