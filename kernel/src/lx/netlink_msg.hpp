// ЫвакОС - ответы NETLINK_ROUTE для программ Linux. Только чтение: список интерфейсов,
// адресов и маршрутов IPv4, как его видит сетевой стек ЫвакОС. Менять сеть через
// netlink нельзя: такие запросы получают "успех" и ничего не делают. Событий нет.
// Этого хватает Go (net.Interfaces, syscall.NetlinkRIB) и sing-box (vishvananda/netlink).
// Без ядра и памяти: проверяется тестом tests/test_lx_netlink.cpp.
#pragma once
#include "../types.h"

namespace yvak::lx::nl {
constexpr yvak::u16 NLMSG_ERROR = 2, NLMSG_DONE = 3;
constexpr yvak::u16 RTM_NEWLINK = 16, RTM_GETLINK = 18, RTM_NEWADDR = 20, RTM_GETADDR = 22,
                    RTM_NEWROUTE = 24, RTM_GETROUTE = 26, RTM_GETRULE = 34;
constexpr yvak::u16 NLM_F_REQUEST = 1, NLM_F_MULTI = 2, NLM_F_ACK = 4, NLM_F_DUMP = 0x300;
constexpr yvak::u8 AF_INET_ = 2, AF_INET6_ = 10;
constexpr yvak::u32 IFF_UP = 1, IFF_BROADCAST = 2, IFF_LOOPBACK = 8, IFF_RUNNING = 0x40, IFF_MULTICAST = 0x1000,
                    IFF_LOWER_UP = 0x10000;
constexpr yvak::u16 IFLA_ADDRESS = 1, IFLA_BROADCAST = 2, IFLA_IFNAME = 3, IFLA_MTU = 4, IFLA_TXQLEN = 13,
                    IFLA_OPERSTATE = 16;
constexpr yvak::u16 IFA_ADDRESS = 1, IFA_LOCAL = 2, IFA_LABEL = 3, IFA_BROADCAST = 4;
constexpr yvak::u16 RTA_DST = 1, RTA_OIF = 4, RTA_GATEWAY = 5, RTA_PRIORITY = 6, RTA_PREFSRC = 7, RTA_TABLE = 15;
constexpr yvak::u8 RT_TABLE_MAIN = 254, RTPROT_KERNEL = 2, RTPROT_BOOT = 3, RT_SCOPE_UNIVERSE = 0,
                   RT_SCOPE_LINK = 253, RT_SCOPE_HOST = 254, RTN_UNICAST = 1;
constexpr yvak::u16 ARPHRD_ETHER = 1, ARPHRD_LOOPBACK = 772;
constexpr yvak::i32 E_NODEV = 19;

struct Iface {
    yvak::u32 index = 0;
    char name[16] = {};
    yvak::u8 mac[6] = {};
    yvak::u32 mtu = 1500;
    bool up = false, loopback = false;
    yvak::u32 ip = 0;          // 0 - адреса нет
    yvak::u8 prefix = 0;
};

struct Route {
    yvak::u32 dst = 0;         // 0 и dstLen 0 - маршрут по умолчанию
    yvak::u8 dstLen = 0;
    yvak::u32 gw = 0;
    yvak::u32 oif = 0;
};

namespace detail {
struct Out {
    yvak::u8* p;
    yvak::u32 cap, len = 0;
    bool full = false;
    Out(yvak::u8* d, yvak::u32 c) : p(d), cap(c) {}
    bool room(yvak::u32 n) const { return !full && len + n <= cap; }
    void put(const void* d, yvak::u32 n) {
        if (!room(n)) { full = true; return; }
        const yvak::u8* s = static_cast<const yvak::u8*>(d);
        for (yvak::u32 i = 0; i < n; ++i) p[len + i] = s[i];
        len += n;
    }
    void zero(yvak::u32 n) { if (!room(n)) { full = true; return; } for (yvak::u32 i = 0; i < n; ++i) p[len + i] = 0; len += n; }
    void pad() { while (!full && (len & 3)) zero(1); }
    void set32(yvak::u32 at, yvak::u32 v) { for (int i = 0; i < 4; ++i) p[at + i] = (yvak::u8)(v >> (8 * i)); }
    void put8(yvak::u8 v) { put(&v, 1); }
    void put16(yvak::u16 v) { put(&v, 2); }
    void put32(yvak::u32 v) { put(&v, 4); }
};

inline yvak::u16 get16(const yvak::u8* p) { return (yvak::u16)(p[0] | p[1] << 8); }
inline yvak::u32 get32(const yvak::u8* p) { return p[0] | (yvak::u32)p[1] << 8 | (yvak::u32)p[2] << 16 | (yvak::u32)p[3] << 24; }

// Сетевой порядок байт для адресов в атрибутах.
inline void putIp(Out& o, yvak::u32 ip) { yvak::u8 b[4] = { (yvak::u8)(ip >> 24), (yvak::u8)(ip >> 16), (yvak::u8)(ip >> 8), (yvak::u8)ip }; o.put(b, 4); }

// Начало сообщения; вернуть его смещение, длину проставит end().
inline yvak::u32 begin(Out& o, yvak::u16 type, yvak::u16 flags, yvak::u32 seq, yvak::u32 pid) {
    yvak::u32 at = o.len;
    o.put32(0); o.put16(type); o.put16(flags); o.put32(seq); o.put32(pid);
    return at;
}
// Сообщение не влезло целиком - откатываем его, чтобы в выходе были только целые.
inline bool end(Out& o, yvak::u32 at) {
    if (o.full) { o.len = at; return false; }
    o.pad();
    if (o.full) { o.len = at; return false; }
    o.set32(at, o.len - at);
    return true;
}
inline void attr(Out& o, yvak::u16 type, const void* d, yvak::u16 n) { o.put16((yvak::u16)(4 + n)); o.put16(type); o.put(d, n); o.pad(); }
inline void attr32(Out& o, yvak::u16 type, yvak::u32 v) { attr(o, type, &v, 4); }
inline void attrIp(Out& o, yvak::u16 type, yvak::u32 ip) { o.put16(8); o.put16(type); putIp(o, ip); }
inline void attrStr(Out& o, yvak::u16 type, const char* s) {
    yvak::u16 n = 0;
    while (s[n] && n < 15) ++n;
    char b[16] = {};
    for (yvak::u16 i = 0; i < n; ++i) b[i] = s[i];
    attr(o, type, b, (yvak::u16)(n + 1));
}

inline bool link(Out& o, const Iface& f, yvak::u16 flags, yvak::u32 seq, yvak::u32 pid) {
    yvak::u32 at = begin(o, RTM_NEWLINK, flags, seq, pid);
    o.put8(0); o.put8(0); o.put16(f.loopback ? ARPHRD_LOOPBACK : ARPHRD_ETHER);
    o.put32(f.index);
    yvak::u32 fl = (f.loopback ? IFF_LOOPBACK : IFF_BROADCAST | IFF_MULTICAST) |
                   (f.up ? IFF_UP | IFF_RUNNING | IFF_LOWER_UP : 0);
    o.put32(fl);
    o.put32(0);
    attrStr(o, IFLA_IFNAME, f.name);
    attr32(o, IFLA_MTU, f.mtu);
    attr32(o, IFLA_TXQLEN, 1000);
    yvak::u8 state = f.up ? 6 : 2;      // IF_OPER_UP или IF_OPER_DOWN
    attr(o, IFLA_OPERSTATE, &state, 1);
    attr(o, IFLA_ADDRESS, f.mac, 6);
    if (!f.loopback) { yvak::u8 bc[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }; attr(o, IFLA_BROADCAST, bc, 6); }
    return end(o, at);
}

inline bool addr(Out& o, const Iface& f, yvak::u16 flags, yvak::u32 seq, yvak::u32 pid) {
    yvak::u32 at = begin(o, RTM_NEWADDR, flags, seq, pid);
    o.put8(AF_INET_); o.put8(f.prefix); o.put8(0x80);     // IFA_F_PERMANENT
    o.put8(f.loopback ? RT_SCOPE_HOST : RT_SCOPE_UNIVERSE);
    o.put32(f.index);
    attrIp(o, IFA_ADDRESS, f.ip);
    attrIp(o, IFA_LOCAL, f.ip);
    if (!f.loopback && f.prefix < 32) attrIp(o, IFA_BROADCAST, f.ip | (0xFFFFFFFFu >> f.prefix));
    attrStr(o, IFA_LABEL, f.name);
    return end(o, at);
}

inline bool route(Out& o, const Route& r, yvak::u16 flags, yvak::u32 seq, yvak::u32 pid) {
    yvak::u32 at = begin(o, RTM_NEWROUTE, flags, seq, pid);
    o.put8(AF_INET_); o.put8(r.dstLen); o.put8(0); o.put8(0);
    o.put8(RT_TABLE_MAIN); o.put8(r.gw ? RTPROT_BOOT : RTPROT_KERNEL);
    o.put8(r.gw ? RT_SCOPE_UNIVERSE : RT_SCOPE_LINK); o.put8(RTN_UNICAST);
    o.put32(0);
    attr32(o, RTA_TABLE, RT_TABLE_MAIN);
    if (r.dstLen) attrIp(o, RTA_DST, r.dst);
    if (r.gw) attrIp(o, RTA_GATEWAY, r.gw);
    attr32(o, RTA_OIF, r.oif);
    return end(o, at);
}

inline void done(Out& o, yvak::u32 seq, yvak::u32 pid) {
    yvak::u32 at = begin(o, NLMSG_DONE, NLM_F_MULTI, seq, pid);
    o.put32(0);
    end(o, at);
}

inline void error(Out& o, const yvak::u8* req, yvak::i32 err, yvak::u32 seq, yvak::u32 pid) {
    yvak::u32 at = begin(o, NLMSG_ERROR, 0, seq, pid);
    o.put(&err, 4);
    o.put(req, 16);
    end(o, at);
}
}

// Ответ на один запрос: целые сообщения подряд, их длина. pid - адрес сокета программы.
inline yvak::u32 answer(const yvak::u8* req, yvak::u32 n, yvak::u32 pid, const Iface* ifs, int nifs,
                        const Route* routes, int nroutes, yvak::u8* out, yvak::u32 cap) {
    using namespace detail;
    Out o(out, cap);
    if (n < 16) return 0;
    yvak::u16 type = get16(req + 4), flags = get16(req + 6);
    yvak::u32 seq = get32(req + 8);
    yvak::u8 family = n > 16 ? req[16] : 0;
    bool dump = (flags & NLM_F_DUMP) == NLM_F_DUMP;
    bool v4 = family == 0 || family == AF_INET_;
    if (type == RTM_GETLINK && !dump) {
        yvak::u32 want = n >= 24 ? get32(req + 20) : 0;
        for (int i = 0; i < nifs; ++i)
            if (ifs[i].index == want) { link(o, ifs[i], 0, seq, pid); return o.len; }
        error(o, req, -E_NODEV, seq, pid);
        return o.len;
    }
    if (dump && (type == RTM_GETLINK || type == RTM_GETADDR || type == RTM_GETROUTE || type == RTM_GETRULE)) {
        for (int i = 0; i < nifs && type == RTM_GETLINK; ++i) link(o, ifs[i], NLM_F_MULTI, seq, pid);
        for (int i = 0; i < nifs && type == RTM_GETADDR && v4; ++i) if (ifs[i].ip) addr(o, ifs[i], NLM_F_MULTI, seq, pid);
        for (int i = 0; i < nroutes && type == RTM_GETROUTE && v4; ++i) route(o, routes[i], NLM_F_MULTI, seq, pid);
        // Обрезанный список лучше, чем обрыв без конца: место под NLMSG_DONE есть всегда,
        // если его хватало хотя бы на него.
        o.full = false;
        if (o.len + 20 > cap) {
            while (o.len && o.len + 20 > cap) {
                yvak::u32 off = 0, last = 0;
                while (off < o.len) { last = off; off += get32(out + off); }
                o.len = last;
            }
        }
        done(o, seq, pid);
        return o.len;
    }
    // Изменения сети, подписки и всё прочее: "принято", если просили подтверждение.
    if (flags & NLM_F_ACK) error(o, req, 0, seq, pid);
    return o.len;
}

// Сколько байт отдать одним recv: целые сообщения, не больше cap. Если даже первое
// длиннее cap, отдаём его одно (программа увидит MSG_TRUNC).
inline yvak::u32 chunk(const yvak::u8* d, yvak::u32 n, yvak::u32 cap) {
    yvak::u32 off = 0;
    while (off + 16 <= n) {
        yvak::u32 len = detail::get32(d + off);
        if (len < 16 || off + len > n) return off ? off : n;
        if (off + len > cap) return off ? off : len;
        off += len;
    }
    return off ? off : n;
}
}
