// ЫвакОС - Wi-Fi Qualcomm Atheros AR9462 и родня (семейство AR9300).

#pragma once
#include "../types.h"

namespace yvak::net::ath9k {
bool probe();
bool present();
const char* name();
const char* status();
bool start();
void stop();
void info(void (*out)(const char*));
}
