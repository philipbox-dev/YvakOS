// ЫвакОС - ответы NETLINK_ROUTE слоя Linux: то, что читают Go (net.Interfaces,
// syscall.NetlinkRIB) и sing-box (vishvananda/netlink).
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include "lx/netlink_msg.hpp"

using namespace yvak;
using namespace yvak::lx::nl;

struct Parsed { u16 type; u16 flags; u32 seq, pid; std::vector<u8> body; };

static std::vector<Parsed> split(const u8* d, u32 n) {
    std::vector<Parsed> out;
    for (u32 off = 0; off + 16 <= n;) {
        u32 len; u16 type, flags; u32 seq, pid;
        memcpy(&len, d + off, 4); memcpy(&type, d + off + 4, 2); memcpy(&flags, d + off + 6, 2);
        memcpy(&seq, d + off + 8, 4); memcpy(&pid, d + off + 12, 4);
        assert(len >= 16 && off + len <= n);
        assert(len % 4 == 0);
        out.push_back({ type, flags, seq, pid, std::vector<u8>(d + off + 16, d + off + len) });
        off += len;
    }
    return out;
}

static std::vector<u8> request(u16 type, u16 flags, u32 seq, u8 family) {
    std::vector<u8> r(32, 0);
    u32 len = 32;
    memcpy(&r[0], &len, 4); memcpy(&r[4], &type, 2); memcpy(&r[6], &flags, 2); memcpy(&r[8], &seq, 4);
    r[16] = family;
    return r;
}

static Iface ifaces[2];
static Route routes[2];

static void setup() {
    ifaces[0] = Iface{};
    ifaces[0].index = 1; strcpy(ifaces[0].name, "lo"); ifaces[0].mtu = 65536; ifaces[0].up = true; ifaces[0].loopback = true;
    ifaces[0].ip = 0x7F000001; ifaces[0].prefix = 8;
    ifaces[1] = Iface{};
    ifaces[1].index = 2; strcpy(ifaces[1].name, "eth0"); ifaces[1].mtu = 1500; ifaces[1].up = true;
    u8 mac[6] = { 0x52, 0x54, 0, 0x12, 0x34, 0x56 }; memcpy(ifaces[1].mac, mac, 6);
    ifaces[1].ip = 0x0A00020F; ifaces[1].prefix = 24;
    routes[0] = Route{ 0, 0, 0x0A000202, 2 };
    routes[1] = Route{ 0x0A000200, 24, 0, 2 };
}

static const u8* attr(const std::vector<u8>& body, u32 skip, u16 want, u16* outLen) {
    for (u32 off = skip; off + 4 <= body.size();) {
        u16 len, type; memcpy(&len, &body[off], 2); memcpy(&type, &body[off + 2], 2);
        if (len < 4) break;
        if (type == want) { *outLen = len - 4; return &body[off + 4]; }
        off += (len + 3) & ~3u;
    }
    return nullptr;
}

static void linkDumpListsInterfaces() {
    auto req = request(RTM_GETLINK, NLM_F_REQUEST | NLM_F_DUMP, 1, 0);
    u8 out[8192];
    u32 n = answer(req.data(), (u32)req.size(), 77, ifaces, 2, routes, 2, out, sizeof out);
    auto m = split(out, n);
    assert(m.size() == 3);
    assert(m[0].type == RTM_NEWLINK && (m[0].flags & NLM_F_MULTI) && m[0].seq == 1 && m[0].pid == 77);
    assert(m[2].type == NLMSG_DONE && m[2].seq == 1);
    i32 idx; memcpy(&idx, &m[1].body[4], 4);
    assert(idx == 2);
    u16 l = 0;
    const u8* name = attr(m[1].body, 16, IFLA_IFNAME, &l);
    assert(name && !strcmp((const char*)name, "eth0"));
    const u8* mac = attr(m[1].body, 16, IFLA_ADDRESS, &l);
    assert(mac && l == 6 && mac[0] == 0x52);
    u32 flags; memcpy(&flags, &m[0].body[8], 4);
    assert(flags & IFF_LOOPBACK);
}

static void addrDumpGivesIpv4() {
    auto req = request(RTM_GETADDR, NLM_F_REQUEST | NLM_F_DUMP, 5, AF_INET_);
    u8 out[8192];
    u32 n = answer(req.data(), (u32)req.size(), 9, ifaces, 2, routes, 2, out, sizeof out);
    auto m = split(out, n);
    assert(m.size() == 3 && m[1].type == RTM_NEWADDR && m[1].body[1] == 24 && m[1].body[0] == AF_INET_);
    u16 l = 0;
    const u8* a = attr(m[1].body, 8, IFA_LOCAL, &l);
    assert(a && l == 4 && a[0] == 10 && a[3] == 15);
}

static void ipv6DumpsAreEmpty() {
    auto req = request(RTM_GETADDR, NLM_F_REQUEST | NLM_F_DUMP, 6, AF_INET6_);
    u8 out[256];
    u32 n = answer(req.data(), (u32)req.size(), 9, ifaces, 2, routes, 2, out, sizeof out);
    auto m = split(out, n);
    assert(m.size() == 1 && m[0].type == NLMSG_DONE);
}

static void routeDumpHasDefault() {
    auto req = request(RTM_GETROUTE, NLM_F_REQUEST | NLM_F_DUMP, 2, AF_INET_);
    u8 out[8192];
    u32 n = answer(req.data(), (u32)req.size(), 9, ifaces, 2, routes, 2, out, sizeof out);
    auto m = split(out, n);
    assert(m.size() == 3 && m[0].type == RTM_NEWROUTE);
    assert(m[0].body[1] == 0 && m[0].body[4] == RT_TABLE_MAIN);
    u16 l = 0;
    const u8* gw = attr(m[0].body, 12, RTA_GATEWAY, &l);
    assert(gw && gw[3] == 2);
    const u8* oif = attr(m[0].body, 12, RTA_OIF, &l);
    u32 o; memcpy(&o, oif, 4);
    assert(o == 2);
}

static void unknownRequestWithAckGetsZeroError() {
    auto req = request(RTM_NEWADDR, NLM_F_REQUEST | NLM_F_ACK, 3, AF_INET_);
    u8 out[256];
    u32 n = answer(req.data(), (u32)req.size(), 9, ifaces, 2, routes, 2, out, sizeof out);
    auto m = split(out, n);
    assert(m.size() == 1 && m[0].type == NLMSG_ERROR);
    i32 err; memcpy(&err, &m[0].body[0], 4);
    assert(err == 0);
}

static void ruleDumpIsEmpty() {
    auto req = request(RTM_GETRULE, NLM_F_REQUEST | NLM_F_DUMP, 4, AF_INET_);
    u8 out[256];
    u32 n = answer(req.data(), (u32)req.size(), 9, ifaces, 2, routes, 2, out, sizeof out);
    assert(split(out, n).size() == 1);
}

static void tooSmallBufferStillTerminates() {
    auto req = request(RTM_GETLINK, NLM_F_REQUEST | NLM_F_DUMP, 1, 0);
    u8 out[40];
    u32 n = answer(req.data(), (u32)req.size(), 9, ifaces, 2, routes, 2, out, sizeof out);
    assert(n <= sizeof out);
}

static void chunksAtMessageBoundaries() {
    auto req = request(RTM_GETLINK, NLM_F_REQUEST | NLM_F_DUMP, 1, 0);
    u8 out[8192];
    u32 n = answer(req.data(), (u32)req.size(), 9, ifaces, 2, routes, 2, out, sizeof out);
    u32 len0, len1;
    memcpy(&len0, out, 4);
    memcpy(&len1, out + len0, 4);
    assert(chunk(out, n, 4096) == n);                 // всё влезает - одним куском
    assert(chunk(out, n, len0 + len1) == len0 + len1); // ровно два сообщения
    assert(chunk(out, n, len0 + len1 - 1) == len0);    // второе не влезло
    assert(chunk(out, n, 8) == len0);                  // даже первое не влезло - отдаём его
}

int main() {
    setup();
    linkDumpListsInterfaces();
    addrDumpGivesIpv4();
    ipv6DumpsAreEmpty();
    routeDumpHasDefault();
    unknownRequestWithAckGetsZeroError();
    ruleDumpIsEmpty();
    tooSmallBufferStillTerminates();
    chunksAtMessageBoundaries();
    std::puts("lx netlink: OK");
}
