// ЫвакОС - внутренности сетевого стека (общие для core/tcp/dhcp/dns).
#pragma once
#include "net.hpp"
#include "../lib/lock.hpp"

namespace yvak::net {
constexpr u16 ETH_IP = 0x0800, ETH_ARP = 0x0806;
constexpr u8  PROTO_ICMP = 1, PROTO_TCP = 6, PROTO_UDP = 17;
constexpr int MAX_FRAME = 1518;
constexpr int MAX_IF = 6;

extern Lock g_lock;
extern u64  g_ver;

inline u16 rd16(const u8* p) { return (u16)((p[0] << 8) | p[1]); }
inline u32 rd32(const u8* p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
inline void wr16(u8* p, u16 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }
inline void wr32(u8* p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }

u32  csumAdd(u32 sum, const u8* data, int len);
u16  csumFin(u32 sum);
u64  nowMs();
void setError(const char* e);

bool ipSend(u32 dst, u8 proto, const u8* payload, int len, Netif* via = nullptr, u32 src = 0, u8 ttl = 64);
Netif* routeFor(u32 dst, u32* nextHop);

bool udpSend(u32 dst, u16 srcPort, u16 dstPort, const u8* data, int len, Netif* via = nullptr, u32 src = 0);

void tcpInput(Netif* nif, u32 src, u32 dst, const u8* seg, int len);
void tcpTick();
void dhcpInput(Netif* nif, const u8* data, int len);
void dhcpTick(Netif* nif);
void dnsInput(u32 src, u16 dstPort, const u8* data, int len);

void e1000Probe();
void rtl8125Probe();
void rtl8168Probe();
}
