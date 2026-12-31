// ЫвакОС - список адаптеров Wi-Fi на USB.
#include "usbwifi.hpp"
#include "rt3070.hpp"
#include "rtl8192eu.hpp"

namespace yvak::net::usbwifi {
namespace {
const Driver DRIVERS[] = {
    { "Ralink RT3070", [](u16 v, u16 p) { return v == 0x148f && p == 0x3070; },
      rt3070::attach, rt3070::detach, rt3070::receive, rt3070::service, rt3070::status },
    { "Realtek RTL8192EU", rtl8192eu::match,
      rtl8192eu::attach, rtl8192eu::detach, rtl8192eu::receive, rtl8192eu::service, rtl8192eu::status },
};
}
const Driver* find(u16 vendor, u16 product) {
    for (const Driver& d : DRIVERS) if (d.match(vendor, product)) return &d;
    return nullptr;
}
}
