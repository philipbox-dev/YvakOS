// ЫвакОС - Wi-Fi Qualcomm Atheros AR9462 и родня (семейство AR9300).
#pragma once
#include "../types.h"

namespace yvak::net::ath9k {
bool probe();                       // найти карту, ничего не включая
void startThread();                 // поднять карту в своём потоке
bool present();
const char* name();
const char* status();
bool start();                       // включить заново, ждёт итога
void stop();
void info(void (*out)(const char*));
}
