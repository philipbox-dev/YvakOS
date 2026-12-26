// ЫвакОС - что идёт через VPN, а что напрямую.
#include <cassert>
#include <cstdio>
#include "net/vpn_route.hpp"

using yvak::net::viaVpn;

constexpr yvak::u32 ip(int a, int b, int c, int d) { return (yvak::u32)a << 24 | (yvak::u32)b << 16 | (yvak::u32)c << 8 | (yvak::u32)d; }

int main() {
    assert(viaVpn(ip(149, 154, 167, 51)));
    assert(viaVpn(ip(8, 8, 8, 8)));
    assert(viaVpn(ip(172, 32, 0, 1)));       // за пределами 172.16/12
    assert(viaVpn(ip(100, 128, 0, 1)));      // за пределами 100.64/10
    assert(!viaVpn(ip(127, 0, 0, 1)));
    assert(!viaVpn(ip(10, 0, 2, 2)));
    assert(!viaVpn(ip(192, 168, 1, 1)));
    assert(!viaVpn(ip(172, 20, 5, 5)));
    assert(!viaVpn(ip(169, 254, 1, 1)));
    assert(!viaVpn(ip(100, 64, 0, 1)));
    assert(!viaVpn(ip(239, 255, 255, 250)));
    assert(!viaVpn(0) && !viaVpn(0xFFFFFFFFu));
    std::puts("vpn route: OK");
}
