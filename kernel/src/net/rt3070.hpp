#pragma once
#include "usbwifi.hpp"
namespace yvak::net::rt3070 {
using usbwifi::Transport;
bool attach(const Transport& io);
void detach();
void receive(const u8* data, int length);
void service();
bool present();
const char* status();
}
