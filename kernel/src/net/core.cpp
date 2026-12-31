// ЫвакОС - сеть: интерфейсы, Ethernet, ARP, IPv4, ICMP, UDP и поток "Сеть".
#include "internal.hpp"
#include "iwlwifi.hpp"
#include "wificard.hpp"
#include "../cpu/pit.hpp"
#include "../sched/sched.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"

namespace yvak::net {
Lock g_lock;
u64  g_ver = 1;

namespace {
Netif* g_if[MAX_IF];
int    g_nif = 0;
const char* g_err = "";

struct ArpEntry {
    u32 ip = 0;
    u8  mac[6] = {};
    Netif* nif = nullptr;
    bool resolved = false;
    u64 stamp = 0;
    int tries = 0;
    int npend = 0;
    int pendLen[2] = {};
    u8  pend[2][MAX_FRAME];
};
constexpr int ARP_N = 24;
ArpEntry g_arp[ARP_N];

struct PingWait { bool active = false, got = false; u32 ip = 0; u16 id = 0, seq = 0; u64 sent = 0, rtt = 0; int ttl = 0; u32 from = 0; bool expired = false; };
PingWait g_ping;

const u8 BCAST[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

bool ethSend(Netif* nif, const u8* dst, u16 type, const u8* payload, int len) {
    if (!nif || !nif->send || len > nif->mtu) return false;
    u8 f[MAX_FRAME];
    memcpy(f, dst, 6);
    memcpy(f + 6, nif->mac, 6);
    wr16(f + 12, type);
    memcpy(f + 14, payload, (usize)len);
    int n = 14 + len;
    if (n < 60) { memset(f + n, 0, (usize)(60 - n)); n = 60; }
    bool ok = nif->send(nif, f, n);
    if (ok) { nif->txPackets++; nif->txBytes += (u64)n; } else nif->txErrors++;
    return ok;
}

void arpRequest(Netif* nif, u32 ip) {
    u8 a[28];
    wr16(a, 1); wr16(a + 2, ETH_IP); a[4] = 6; a[5] = 4; wr16(a + 6, 1);
    memcpy(a + 8, nif->mac, 6); wr32(a + 14, nif->ip);
    memset(a + 18, 0, 6); wr32(a + 24, ip);
    ethSend(nif, BCAST, ETH_ARP, a, 28);
}

ArpEntry* arpFind(u32 ip) {
    for (auto& e : g_arp) if (e.ip == ip && e.nif) return &e;
    return nullptr;
}

ArpEntry* arpSlot(u32 ip, Netif* nif) {
    ArpEntry* e = arpFind(ip);
    if (e) return e;
    ArpEntry* old = &g_arp[0];
    for (auto& x : g_arp) {
        if (!x.nif) { old = &x; break; }
        if (x.stamp < old->stamp) old = &x;
    }
    *old = ArpEntry{};
    old->ip = ip; old->nif = nif;
    return old;
}

void arpLearn(Netif* nif, u32 ip, const u8* mac, bool create) {
    ArpEntry* e = arpFind(ip);
    if (!e && !create) return;
    if (!e) e = arpSlot(ip, nif);
    memcpy(e->mac, mac, 6);
    e->nif = nif;
    e->resolved = true;
    e->stamp = nowMs();
    e->tries = 0;
    for (int i = 0; i < e->npend; ++i) {
        memcpy(e->pend[i], mac, 6);
        if (nif->send(nif, e->pend[i], e->pendLen[i])) { nif->txPackets++; nif->txBytes += (u64)e->pendLen[i]; }
    }
    e->npend = 0;
}

void arpInput(Netif* nif, const u8* a, int len) {
    if (len < 28 || rd16(a) != 1 || rd16(a + 2) != ETH_IP) return;
    u16 op = rd16(a + 6);
    u32 sip = rd32(a + 14), tip = rd32(a + 24);
    bool forUs = nif->ip && tip == nif->ip;
    if (sip) arpLearn(nif, sip, a + 8, forUs);
    if (op == 1 && forUs) {
        u8 r[28];
        wr16(r, 1); wr16(r + 2, ETH_IP); r[4] = 6; r[5] = 4; wr16(r + 6, 2);
        memcpy(r + 8, nif->mac, 6); wr32(r + 14, nif->ip);
        memcpy(r + 18, a + 8, 6); wr32(r + 24, sip);
        ethSend(nif, a + 8, ETH_ARP, r, 28);
    }
}

void arpTick() {
    u64 now = nowMs();
    for (auto& e : g_arp) {
        if (!e.nif) continue;
        if (e.resolved) {
            if (now - e.stamp > 10 * 60 * 1000) e = ArpEntry{};
            continue;
        }
        if (now - e.stamp >= 1000) {
            if (++e.tries > 3) { e = ArpEntry{}; continue; }
            e.stamp = now;
            arpRequest(e.nif, e.ip);
        }
    }
}

void icmpInput(Netif* nif, u32 src, const u8* ip, const u8* d, int len, int ttl) {
    (void)nif; (void)ip;
    if (len < 8 || csumFin(csumAdd(0, d, len)) != 0) return;
    if (d[0] == 8) {
        u8 r[1500];
        if (len > 1480) return;
        memcpy(r, d, (usize)len);
        r[0] = 0; r[2] = r[3] = 0;
        wr16(r + 2, csumFin(csumAdd(0, r, len)));
        ipSend(src, PROTO_ICMP, r, len);
    } else if (d[0] == 0 && g_ping.active && !g_ping.got && src == g_ping.ip &&
               rd16(d + 4) == g_ping.id && rd16(d + 6) == g_ping.seq) {
        g_ping.got = true;
        g_ping.rtt = nowMs() - g_ping.sent;
        g_ping.ttl = ttl;
        g_ping.from = src;
    } else if ((d[0] == 11 || d[0] == 3) && g_ping.active && !g_ping.got && len >= 8 + 20 + 8) {
        // Маршрутизатор вернул начало нашего пакета: по нему видно, что ответ на наш вопрос.
        const u8* q = d + 8;
        int ihl = (q[0] & 15) * 4;
        if (ihl < 20 || len < 8 + ihl + 8 || q[9] != PROTO_ICMP || rd32(q + 16) != g_ping.ip) return;
        if (rd16(q + ihl + 4) != g_ping.id || rd16(q + ihl + 6) != g_ping.seq) return;
        g_ping.got = true; g_ping.expired = true;
        g_ping.rtt = nowMs() - g_ping.sent;
        g_ping.from = src;
    }
}

// Ответ на udpAsk: ждём один, с нужного адреса и порта.
struct UdpWait { bool active = false; u32 ip = 0; u16 port = 0, local = 0; u8 data[1500]; int len = -1; };
UdpWait g_ask;

// Ответы на udpAskAll подряд: адрес, длина, данные.
struct UdpGather { bool active = false; u16 local = 0; int len = 0; u8 data[32768]; };
UdpGather g_gather;

UdpHook g_udpHook = nullptr, g_udpService = nullptr;
u16 g_udpServicePort = 0;

void udpInput(Netif* nif, u32 src, u32 dst, const u8* d, int len) {
    if (len < 8) return;
    u16 sport = rd16(d), dport = rd16(d + 2), ulen = rd16(d + 4);
    if (ulen < 8 || ulen > len) return;
    const u8* p = d + 8;
    int n = ulen - 8;
    if (g_ask.active && g_ask.len < 0 && src == g_ask.ip && sport == g_ask.port && dport == g_ask.local) {
        if (n > (int)sizeof(g_ask.data)) n = sizeof(g_ask.data);     // кадр бывает длиннее обычного
        memcpy(g_ask.data, p, (usize)n);
        g_ask.len = n;
        return;
    }
    if (g_gather.active && dport == g_gather.local) {
        if (g_gather.len + 6 + n <= (int)sizeof(g_gather.data)) {
            u8* q = g_gather.data + g_gather.len;
            wr32(q, src); wr16(q + 4, (u16)n); memcpy(q + 6, p, (usize)n);
            g_gather.len += 6 + n;
        }
        return;
    }
    if (g_udpService && dport == g_udpServicePort && g_udpService(src, dst, sport, dport, p, n)) return;
    if (g_udpHook && g_udpHook(src, dst, sport, dport, p, n)) return;
    if (dport == 68) dhcpInput(nif, p, n);
    else if (sport == 53) dnsInput(src, dport, p, n);
}

// ---- петля: 127.0.0.0/8 и свои адреса ----
// Пакет себе не уходит в драйвер: кладём его в кольцо, сетевой поток разбирает его как
// входящий. Отдельное кольцо, а не прямой вызов: отправляют и из разбора входящих
// (TCP отвечает на SYN), а вложенный разбор под тем же замком нам ни к чему.
constexpr int LO_SLOTS = 256;
constexpr int LO_MTU = 1500;
struct LoPacket { u16 len; u8 data[LO_MTU]; };
LoPacket* g_loRing = nullptr;
int g_loHead = 0, g_loCount = 0;
Lock g_loLock;
Netif g_lo;

bool isLoopback(u32 dst) {
    if ((dst >> 24) == 127) return true;
    for (int i = 0; i < g_nif; ++i) if (g_if[i]->configured && g_if[i]->ip && g_if[i]->ip == dst) return true;
    return false;
}

void ensureLo() {
    if (g_lo.configured) return;
    g_lo.loop = true; g_lo.name[0] = 'l'; g_lo.name[1] = 'o'; g_lo.name[2] = 0;
    g_lo.ip = 0x7F000001; g_lo.mask = 0xFF000000;
    g_lo.mtu = LO_MTU; g_lo.link = true; g_lo.configured = true;
}

bool loSend(const u8* ip, int len) {
    if (len > LO_MTU) { setError("пакет больше MTU"); return false; }
    Guard g(g_loLock);
    if (!g_loRing) {
        g_loRing = static_cast<LoPacket*>(heap::kmalloc(sizeof(LoPacket) * LO_SLOTS));
        if (!g_loRing) return false;
    }
    if (g_loCount >= LO_SLOTS) return false;           // как переполненная очередь драйвера
    LoPacket& p = g_loRing[(g_loHead + g_loCount) % LO_SLOTS];
    p.len = (u16)len;
    memcpy(p.data, ip, (usize)len);
    ++g_loCount;
    g_lo.txPackets++;
    return true;
}

void ipInput(Netif* nif, const u8* p, int len);

// Разобрать накопленное (сетевой поток, под g_lock).
bool loDrain() {
    static u8 buf[LO_MTU];
    bool any = false;
    for (int k = 0; k < 64; ++k) {
        int n;
        {
            Guard g(g_loLock);
            if (!g_loCount) break;
            LoPacket& p = g_loRing[g_loHead];
            n = p.len;
            memcpy(buf, p.data, (usize)n);
            g_loHead = (g_loHead + 1) % LO_SLOTS;
            --g_loCount;
        }
        g_lo.rxPackets++;
        ipInput(&g_lo, buf, n);
        any = true;
    }
    return any;
}

void ipInput(Netif* nif, const u8* p, int len) {
    if (len < 20 || (p[0] >> 4) != 4) return;
    int ihl = (p[0] & 0xF) * 4;
    int total = rd16(p + 2);
    if (ihl < 20 || total < ihl || total > len) return;
    if (csumFin(csumAdd(0, p, ihl)) != 0) return;
    if ((rd16(p + 6) & 0x3FFF) != 0) return;
    u32 src = rd32(p + 12), dst = rd32(p + 16);
    bool bcast = dst == 0xFFFFFFFFu || (nif->mask && (dst | nif->mask) == 0xFFFFFFFFu);
    // Из сети петля и наш собственный адрес прийти не могут: так выдают себя за программу на этом
    // же компьютере. До получения адреса принимаем только то, что нужно DHCP.
    if (nif == &g_lo) { if (!isLoopback(dst)) return; }
    else if (isLoopback(src) || (dst >> 24) == 127 || (nif->ip ? dst != nif->ip && !bcast : p[9] != PROTO_UDP)) return;

    const u8* d = p + ihl;
    int n = total - ihl;
    switch (p[9]) {
        case PROTO_ICMP: icmpInput(nif, src, p, d, n, p[8]); break;
        case PROTO_UDP:  udpInput(nif, src, dst, d, n); break;
        case PROTO_TCP:  if (!bcast) tcpInput(nif, src, dst, d, n); break;
    }
}

void frameInput(Netif* nif, const u8* f, int len) {
    if (len < 14) return;
    nif->rxPackets++;
    nif->rxBytes += (u64)len;
    u16 type = rd16(f + 12);
    if (type == ETH_ARP) arpInput(nif, f + 14, len - 14);
    else if (type == ETH_IP) ipInput(nif, f + 14, len - 14);
}

u16 g_ipId = 1;

[[noreturn]] void thread() {
    static u8 buf[2048];
    u64 lastTick = 0, lastSlow = 0;
    for (;;) {
        bool any = false;
        g_lock.lock();
        if (g_loCount && loDrain()) any = true;
        for (int i = 0; i < g_nif; ++i) {
            Netif* nif = g_if[i];
            if (!nif->poll || nif->down) continue;
            for (int k = 0; k < 64; ++k) {
                int n = nif->poll(nif, buf, sizeof(buf));
                if (n <= 0) break;
                frameInput(nif, buf, n);
                any = true;
            }
        }
        u64 now = nowMs();
        if (now - lastTick >= 10) {
            lastTick = now;
            tcpTick();
        }
        if (now - lastSlow >= 100) {
            lastSlow = now;
            arpTick();
            for (int i = 0; i < g_nif; ++i) {
                Netif* nif = g_if[i];
                if (nif->tick) nif->tick(nif);
                if (nif->down) nif->link = false;
                if (nif->link != nif->wasLink) {
                    nif->wasLink = nif->link;
                    klog::f("net: %s - %s\n", nif->name, nif->link ? "связь есть" : "связи нет");
                    if (!nif->link && nif->dhcpState >= 0) { nif->configured = false; nif->ip = 0; }
                    nif->dhcpState = nif->dhcpState < 0 ? -1 : 0;
                    nif->dhcpNext = now;
                    ++g_ver;
                }
                dhcpTick(nif);
            }
        }
        g_lock.unlock();
        if (!any) {
            sched::nap();
        }
    }
}
}

u32 csumAdd(u32 sum, const u8* d, int len) {
    int i = 0;
    for (; i + 1 < len; i += 2) sum += (u32)((d[i] << 8) | d[i + 1]);
    if (i < len) sum += (u32)(d[i] << 8);
    return sum;
}
u16 csumFin(u32 sum) {
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (u16)~sum;
}
u64 nowMs() { u64 hz = pit::hz() ? pit::hz() : 1000; return pit::ticks() * 1000 / hz; }
void setError(const char* e) { g_err = e; }
const char* lastError() { return g_err; }

Netif* routeFor(u32 dst, u32* nextHop) {
    if ((dst >> 24) == 127) { ensureLo(); if (nextHop) *nextHop = dst; return &g_lo; }
    for (int i = 0; i < g_nif; ++i) {
        Netif* n = g_if[i];
        if (n->configured && n->link && n->mask && (dst & n->mask) == (n->ip & n->mask)) {
            if (nextHop) *nextHop = dst;
            return n;
        }
    }
    // Шлюз по умолчанию: сначала проводная сеть и Wi-Fi, USB-сеть - последней. На Мостехе
    // кроме Realtek есть USB-сеть ASIX (CDC-NCM): она поднимается раньше, и если получит
    // адрес в сети без выхода наружу, весь интернет ушёл бы в неё.
    for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i < g_nif; ++i) {
            Netif* n = g_if[i];
            if ((n->kind == NIF_USB) != (pass == 1)) continue;
            if (n->configured && n->link && n->gw) {
                if (nextHop) *nextHop = n->gw;
                return n;
            }
        }
    return nullptr;
}

bool ipSend(u32 dst, u8 proto, const u8* payload, int len, Netif* via, u32 src, u8 ttl) {
    if (!via && isLoopback(dst)) {
        ensureLo();
        if (len + 20 > LO_MTU) { setError("пакет больше MTU"); return false; }
        u8 ip[LO_MTU];
        ip[0] = 0x45; ip[1] = 0;
        wr16(ip + 2, (u16)(20 + len));
        wr16(ip + 4, g_ipId++);
        wr16(ip + 6, 0x4000);
        ip[8] = ttl; ip[9] = proto;
        ip[10] = ip[11] = 0;
        wr32(ip + 12, src ? src : ((dst >> 24) == 127 ? g_lo.ip : dst));
        wr32(ip + 16, dst);
        wr16(ip + 10, csumFin(csumAdd(0, ip, 20)));
        memcpy(ip + 20, payload, (usize)len);
        return loSend(ip, 20 + len);
    }
    u32 hop = dst;
    Netif* nif = via;
    if (!nif) nif = routeFor(dst, &hop);
    else if (dst != 0xFFFFFFFFu && nif->configured && nif->mask && (dst & nif->mask) != (nif->ip & nif->mask) && nif->gw) hop = nif->gw;
    if (!nif) { setError("нет маршрута (сеть не подключена)"); return false; }
    if (len + 20 > nif->mtu) { setError("пакет больше MTU"); return false; }

    u8 f[MAX_FRAME];
    u8* ip = f + 14;
    ip[0] = 0x45; ip[1] = 0;
    wr16(ip + 2, (u16)(20 + len));
    wr16(ip + 4, g_ipId++);
    wr16(ip + 6, 0x4000);
    ip[8] = ttl; ip[9] = proto;
    ip[10] = ip[11] = 0;
    wr32(ip + 12, src ? src : nif->ip);
    if (via && src == 0 && !nif->ip) wr32(ip + 12, 0);
    wr32(ip + 16, dst);
    wr16(ip + 10, csumFin(csumAdd(0, ip, 20)));
    memcpy(ip + 20, payload, (usize)len);
    int n = 14 + 20 + len;

    memcpy(f + 6, nif->mac, 6);
    wr16(f + 12, ETH_IP);
    if (n < 60) { memset(f + n, 0, (usize)(60 - n)); n = 60; }

    bool bcast = dst == 0xFFFFFFFFu || (nif->mask && (dst | nif->mask) == 0xFFFFFFFFu);
    if (bcast) {
        memcpy(f, BCAST, 6);
    } else if ((dst >> 28) == 14) {                        // многоадресный: MAC считается из адреса
        const u8 m[6] = { 1, 0, 0x5E, (u8)(dst >> 16 & 0x7F), (u8)(dst >> 8), (u8)dst };
        memcpy(f, m, 6);
    } else {
        ArpEntry* e = arpFind(hop);
        if (e && e->resolved) {
            memcpy(f, e->mac, 6);
        } else {
            if (!e) {
                e = arpSlot(hop, nif);
                e->stamp = nowMs();
                arpRequest(nif, hop);
            }
            if (e->npend < 2) { memcpy(e->pend[e->npend], f, (usize)n); e->pendLen[e->npend++] = n; }
            return true;
        }
    }
    bool ok = nif->send(nif, f, n);
    if (ok) { nif->txPackets++; nif->txBytes += (u64)n; } else { nif->txErrors++; setError("драйвер не смог отправить"); }
    return ok;
}

void setUdpHook(UdpHook h) { g_udpHook = h; }
void setUdpService(u16 port, UdpHook h) { g_udpServicePort = port; g_udpService = h; }
bool udpSendTo(u32 dst, u16 srcPort, u16 dstPort, const void* data, int len) {
    return udpSend(dst, srcPort, dstPort, static_cast<const u8*>(data), len);
}

bool udpSend(u32 dst, u16 srcPort, u16 dstPort, const u8* data, int len, Netif* via, u32 src) {
    u8 u[1500];
    if (len > 1472) return false;
    wr16(u, srcPort); wr16(u + 2, dstPort); wr16(u + 4, (u16)(8 + len)); u[6] = u[7] = 0;
    memcpy(u + 8, data, (usize)len);

    Netif* nif = via ? via : routeFor(dst, nullptr);
    u32 sip = src ? src : (nif ? nif->ip : 0);
    u8 ph[12];
    wr32(ph, sip); wr32(ph + 4, dst); ph[8] = 0; ph[9] = PROTO_UDP; wr16(ph + 10, (u16)(8 + len));
    u16 cs = csumFin(csumAdd(csumAdd(0, ph, 12), u, 8 + len));
    wr16(u + 6, cs ? cs : 0xFFFF);
    return ipSend(dst, PROTO_UDP, u, 8 + len, via, src);
}

void init() {
    e1000Probe();
    rtl8125Probe();
    rtl8168Probe();
    iwl::probe();
    wificard::probe();
}

void startThread() {
    int id = sched::create(thread, 64 * 1024);
    sched::setName(id, "Сеть");
    sched::setAnyCpu(id);
    wificard::startThread();
}

int addIf(Netif* nif) {
    Guard g(g_lock);
    if (g_nif >= MAX_IF) return -1;

    if (!nif->name[0]) {
        const char* base = nif->kind == 1 ? "usb" : nif->kind == 2 ? "wlan" : "eth";
        int idx = 0;
        for (int i = 0; i < g_nif; ++i) if (g_if[i]->kind == nif->kind) ++idx;
        int k = 0; for (; base[k]; ++k) nif->name[k] = base[k];
        nif->name[k++] = (char)('0' + idx); nif->name[k] = 0;
    }
    g_if[g_nif++] = nif;
    nif->dhcpNext = nowMs();
    char m[18]; macStr(nif->mac, m);
    klog::f("net: %s - %s, MAC %s\n", nif->name, nif->desc, m);
    ++g_ver;
    return g_nif - 1;
}

void removeIf(Netif* nif) {
    Guard g(g_lock);
    for (int i = 0; i < g_nif; ++i) if (g_if[i] == nif) {
        for (int k = i + 1; k < g_nif; ++k) g_if[k - 1] = g_if[k];
        --g_nif;
        for (auto& e : g_arp) if (e.nif == nif) e = ArpEntry{};
        klog::f("net: %s отключён\n", nif->name);
        ++g_ver;
        return;
    }
}

int ifCount() { return g_nif; }
Netif* ifAt(int i) { return i >= 0 && i < g_nif ? g_if[i] : nullptr; }
Netif* primary() {
    for (int i = 0; i < g_nif; ++i) if (g_if[i]->configured && g_if[i]->link && g_if[i]->gw) return g_if[i];
    for (int i = 0; i < g_nif; ++i) if (g_if[i]->configured && g_if[i]->link) return g_if[i];
    return nullptr;
}
bool online() { return primary() != nullptr; }
u64 version() { return g_ver; }

bool parseIp(const char* s, u32& ip) {
    u32 v = 0; int parts = 0;
    while (parts < 4) {
        if (*s < '0' || *s > '9') return false;
        u32 x = 0; int dig = 0;
        while (*s >= '0' && *s <= '9') { x = x * 10 + (u32)(*s++ - '0'); if (++dig > 3) return false; }
        if (x > 255) return false;
        v = (v << 8) | x; ++parts;
        if (parts < 4) { if (*s != '.') return false; ++s; }
    }
    if (*s) return false;
    ip = v;
    return true;
}

void ipStr(u32 ip, char* out) {
    int o = 0;
    for (int i = 3; i >= 0; --i) {
        u32 b = (ip >> (i * 8)) & 0xFF;
        if (b >= 100) out[o++] = (char)('0' + b / 100);
        if (b >= 10) out[o++] = (char)('0' + b / 10 % 10);
        out[o++] = (char)('0' + b % 10);
        if (i) out[o++] = '.';
    }
    out[o] = 0;
}

void macStr(const u8* m, char* out) {
    const char* h = "0123456789abcdef";
    int o = 0;
    for (int i = 0; i < 6; ++i) { out[o++] = h[m[i] >> 4]; out[o++] = h[m[i] & 15]; if (i < 5) out[o++] = ':'; }
    out[o] = 0;
}

namespace {
int echo(u32 ip, int timeoutMs, int seq, int* ttl, u8 hops, u32* from, bool* expired) {
    g_lock.lock();
    u8 d[64];
    static u16 id = 0x5900;
    ++id;
    d[0] = 8; d[1] = 0; d[2] = d[3] = 0;
    wr16(d + 4, id); wr16(d + 6, (u16)seq);
    for (int i = 8; i < 64; ++i) d[i] = (u8)('a' + i % 26);
    wr16(d + 2, csumFin(csumAdd(0, d, 64)));
    g_ping = PingWait{};
    g_ping.active = true; g_ping.ip = ip; g_ping.id = id; g_ping.seq = (u16)seq;
    g_ping.sent = nowMs();
    bool ok = ipSend(ip, PROTO_ICMP, d, 64, nullptr, 0, hops);
    g_lock.unlock();
    if (!ok) return -1;
    u64 t0 = nowMs();
    while (nowMs() - t0 < (u64)timeoutMs) {
        if (g_ping.got) break;
        sched::nap();
    }
    g_lock.lock();
    int r = g_ping.got ? (int)g_ping.rtt : -1;
    if (ttl) *ttl = g_ping.ttl;
    if (from) *from = g_ping.from;
    if (expired) *expired = g_ping.expired;
    g_ping.active = false;
    g_lock.unlock();
    if (r < 0) setError("нет ответа");
    return r;
}
}

int ping(u32 ip, int timeoutMs, int seq, int* ttl) {
    bool expired = false;
    int r = echo(ip, timeoutMs, seq, ttl, 64, nullptr, &expired);
    if (expired) { setError("узел недоступен"); return -1; }
    return r;
}

int probe(u32 ip, int hops, int timeoutMs, u32* from, bool* done) {
    static int seq = 0;
    bool expired = false;
    int r = echo(ip, timeoutMs, ++seq & 0xFFFF, nullptr, (u8)hops, from, &expired);
    if (done) *done = r >= 0 && (!expired || (from && *from == ip));
    return r;
}

int neighbours(Neighbour* out, int max) {
    Guard g(g_lock);
    int n = 0;
    for (const ArpEntry& e : g_arp) {
        if (!e.ip || !e.nif || n >= max) continue;
        Neighbour& o = out[n++];
        o.ip = e.ip; o.nif = e.nif; o.known = e.resolved; o.ageMs = nowMs() - e.stamp;
        memcpy(o.mac, e.mac, 6);
    }
    return n;
}

void forgetNeighbours() {
    Guard g(g_lock);
    for (ArpEntry& e : g_arp) e = ArpEntry{};
}

const Netif* loopback() { Guard g(g_lock); ensureLo(); return &g_lo; }

void clearAddress(Netif* nif) {
    Guard g(g_lock);
    nif->dhcpState = -1; nif->configured = false;
    nif->ip = nif->mask = nif->gw = 0;
    ++g_ver;
}
void setGateway(Netif* nif, u32 gw) { Guard g(g_lock); nif->gw = gw; ++g_ver; }
const Netif* route(u32 dst, u32& nextHop) {
    Guard g(g_lock);
    if (isLoopback(dst)) { ensureLo(); nextHop = dst; return &g_lo; }
    return routeFor(dst, &nextHop);
}

void setDown(Netif* nif, bool down) {
    Guard g(g_lock);
    if (nif->down == down) return;
    nif->down = down;
    // Не всякий драйвер сообщает о связи каждый такт, поэтому помним, какой она была.
    if (down) nif->linkSaved = nif->link;
    nif->link = !down && nif->linkSaved;
    ++g_ver;
}

int udpAsk(u32 ip, u16 port, const void* req, int reqLen, void* out, int cap, int timeoutMs) {
    static Lock one;
    static u16 local = 41000;
    Guard only(one);
    {
        Guard g(g_lock);
        g_ask.ip = ip; g_ask.port = port; g_ask.local = ++local; g_ask.len = -1; g_ask.active = true;
        if (!udpSend(ip, g_ask.local, port, static_cast<const u8*>(req), reqLen)) { g_ask.active = false; return -1; }
    }
    u64 t0 = nowMs();
    while (g_ask.len < 0 && nowMs() - t0 < (u64)timeoutMs) sched::nap();
    Guard g(g_lock);
    g_ask.active = false;
    int n = g_ask.len;
    if (n < 0) { setError("нет ответа"); return -1; }
    if (n > cap) n = cap;
    memcpy(out, g_ask.data, (usize)n);
    return n;
}

bool udpAskAll(u32 ip, u16 port, const void* req, int reqLen, int ms, UdpAnswer got, void* ctx) {
    static Lock one;
    static u16 local = 42000;
    Guard only(one);
    {
        Guard g(g_lock);
        g_gather.local = ++local; g_gather.len = 0; g_gather.active = true;
        if (!udpSend(ip, g_gather.local, port, static_cast<const u8*>(req), reqLen)) { g_gather.active = false; return false; }
    }
    sched::nap(ms);
    { Guard g(g_lock); g_gather.active = false; }
    for (int at = 0; at + 6 <= g_gather.len;) {
        const u8* q = g_gather.data + at;
        int n = rd16(q + 4);
        got(ctx, rd32(q), q + 6, n);
        at += 6 + n;
    }
    return true;
}

void setStatic(Netif* nif, u32 ip, u32 mask, u32 gw, u32 dns) {
    Guard g(g_lock);
    if (!ip) { nif->dhcpState = 0; nif->configured = false; nif->ip = 0; nif->dhcpNext = nowMs(); ++g_ver; return; }
    nif->dhcpState = -1;
    nif->ip = ip; nif->mask = mask; nif->gw = gw; nif->dns = dns; nif->dns2 = 0;
    nif->configured = true;
    ++g_ver;
}

void renew(Netif* nif) {
    Guard g(g_lock);
    nif->dhcpState = 0; nif->dhcpNext = nowMs(); nif->dhcpTries = 0;
    ++g_ver;
}
}
