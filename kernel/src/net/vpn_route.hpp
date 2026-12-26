// ЫвакОС - какие соединения идут через VPN. Своя машина, локальная сеть, служебные и
// групповые адреса - напрямую: иначе VPN отрезал бы принтер, роутер и сам себя.
#pragma once
#include "../types.h"

namespace yvak::net {
inline bool inNet(yvak::u32 ip, yvak::u32 net, int bits) { return (ip >> (32 - bits)) == (net >> (32 - bits)); }

inline bool viaVpn(yvak::u32 ip) {
    constexpr yvak::u32 A10 = 0x0A000000, A127 = 0x7F000000, A169 = 0xA9FE0000, A172 = 0xAC100000,
                        A192 = 0xC0A80000, CGNAT = 0x64400000, MULTICAST = 0xE0000000;
    if (!ip || ip == 0xFFFFFFFFu) return false;
    if (inNet(ip, A10, 8) || inNet(ip, A127, 8) || inNet(ip, A169, 16) || inNet(ip, A172, 12) ||
        inNet(ip, A192, 16) || inNet(ip, CGNAT, 10) || inNet(ip, MULTICAST, 4)) return false;
    return true;
}
}
