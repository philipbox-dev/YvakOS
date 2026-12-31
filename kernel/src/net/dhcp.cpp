// ЫвакОС - DHCP-клиент (RFC 2131): DISCOVER -> OFFER -> REQUEST -> ACK.

#include "internal.hpp"
#include "tls.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../cpu/pit.hpp"

namespace yvak::net {
namespace {
constexpr u32 MAGIC = 0x63825363;

int buildBase(Netif* nif, u8* b, u8 type) {
    memset(b, 0, 300);
    b[0] = 1; b[1] = 1; b[2] = 6; b[3] = 0;
    wr32(b + 4, nif->dhcpXid);
    wr16(b + 10, 0x8000);
    memcpy(b + 28, nif->mac, 6);
    wr32(b + 236, MAGIC);
    int o = 240;
    b[o++] = 53; b[o++] = 1; b[o++] = type;
    b[o++] = 61; b[o++] = 7; b[o++] = 1; memcpy(b + o, nif->mac, 6); o += 6;
    b[o++] = 12; b[o++] = 4; memcpy(b + o, "yvak", 4); o += 4;
    b[o++] = 55; b[o++] = 4; b[o++] = 1; b[o++] = 3; b[o++] = 6; b[o++] = 51;
    return o;
}

void sendDiscover(Netif* nif) {
    u8 b[320];
    tls::randomBytes(&nif->dhcpXid, sizeof(nif->dhcpXid));
    int o = buildBase(nif, b, 1);
    b[o++] = 255;
    udpSend(0xFFFFFFFFu, 68, 67, b, o < 300 ? 300 : o, nif, 0);
    nif->dhcpState = 1;
}

void sendRequest(Netif* nif) {
    u8 b[320];
    int o = buildBase(nif, b, 3);
    b[o++] = 50; b[o++] = 4; wr32(b + o, nif->dhcpOffer); o += 4;
    b[o++] = 54; b[o++] = 4; wr32(b + o, nif->dhcpServer); o += 4;
    b[o++] = 255;
    udpSend(0xFFFFFFFFu, 68, 67, b, o < 300 ? 300 : o, nif, 0);
    nif->dhcpState = 2;
}
}

void dhcpInput(Netif* nif, const u8* d, int len) {
    if (len < 240 || d[0] != 2 || rd32(d + 4) != nif->dhcpXid || rd32(d + 236) != MAGIC) return;
    if (memcmp(d + 28, nif->mac, 6) != 0) return;
    u32 yi = rd32(d + 16);
    u8 type = 0; u32 server = 0, mask = 0, router = 0, dns = 0, dns2 = 0, lease = 3600;
    for (int i = 240; i < len;) {
        u8 opt = d[i];
        if (opt == 0) { ++i; continue; }
        if (opt == 255 || i + 1 >= len) break;
        int l = d[i + 1];
        const u8* v = d + i + 2;
        if (i + 2 + l > len) break;
        switch (opt) {
            case 53: if (l >= 1) type = v[0]; break;
            case 54: if (l >= 4) server = rd32(v); break;
            case 1:  if (l >= 4) mask = rd32(v); break;
            case 3:  if (l >= 4) router = rd32(v); break;
            case 6:  if (l >= 4) dns = rd32(v); if (l >= 8) dns2 = rd32(v + 4); break;
            case 51: if (l >= 4) lease = rd32(v); break;
        }
        i += 2 + l;
    }
    // Адрес из ответа чужой, проверяем: петля и рассылочные адреса сетевой карте не годятся.
    u8 top = (u8)(yi >> 24);
    if ((type == 2 || type == 5) && (!top || top == 127 || top >= 224)) return;
    if (type == 2 && nif->dhcpState == 1) {
        nif->dhcpOffer = yi;
        nif->dhcpServer = server;
        sendRequest(nif);
        nif->dhcpNext = nowMs() + 3000;
    } else if (type == 5 && nif->dhcpState == 2) {
        nif->ip = yi; nif->mask = mask ? mask : 0xFFFFFF00u; nif->gw = router;
        nif->dns = dns ? dns : router; nif->dns2 = dns2;
        nif->dhcpLease = lease;
        nif->configured = true;
        nif->dhcpState = 3;
        nif->dhcpTries = 0;
        u64 renewMs = (u64)(lease > 60 ? lease : 60) * 1000 / 2;
        nif->dhcpRenewAt = nowMs() + renewMs;
        char a[16], g[16], n[16];
        ipStr(nif->ip, a); ipStr(nif->gw, g); ipStr(nif->dns, n);
        klog::f("dhcp: %s получил %s, шлюз %s, DNS %s, аренда %u с\n", nif->name, a, g, n, lease);
        ++g_ver;
    } else if (type == 6 && nif->dhcpState == 2) {
        nif->dhcpState = 0;
        nif->dhcpNext = nowMs() + 1000;
    }
}

void dhcpTick(Netif* nif) {
    if (nif->dhcpState < 0 || !nif->link) return;
    u64 now = nowMs();
    if (nif->dhcpState == 3) {
        if (now >= nif->dhcpRenewAt) {
            nif->dhcpState = 0;
        }
        return;
    }
    if (now < nif->dhcpNext) return;
    if (nif->dhcpState == 0 || nif->dhcpState == 1 || nif->dhcpState == 2) {
        int t = nif->dhcpTries++;
        u64 wait = 2000u << (t < 4 ? t : 4);
        if (wait > 30000) wait = 30000;
        if (t == 0 || nif->dhcpState != 2) {
            if (t) klog::f("dhcp: %s - нет ответа, ещё раз\n", nif->name);
            sendDiscover(nif);
        } else sendRequest(nif);
        nif->dhcpNext = now + wait;
    }
}
}
