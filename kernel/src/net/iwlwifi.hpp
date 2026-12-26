// ЫвакОС - Wi-Fi Intel Wireless 7260 / 3160 (семейство 7000, прошивка MVM).

#pragma once
#include "../types.h"

namespace yvak::net::iwl {
bool probe();
bool present();
const char* name();
const char* status();
bool start();
void stop();
void info(void (*out)(const char*));
void fwInfo(void (*out)(const char*));
}
