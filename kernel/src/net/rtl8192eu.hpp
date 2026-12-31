#pragma once
#include "usbwifi.hpp"
namespace yvak::net::rtl8192eu {
bool match(u16 vendor, u16 product);
bool attach(const usbwifi::Transport& io);
void detach();
void receive(const u8* data, int length);
void service();
const char* status();
}
