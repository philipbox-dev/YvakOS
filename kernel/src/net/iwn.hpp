// ЫвакОС - Wi-Fi Intel WiFi Link 5100 и 5300 (ноутбуки 2008-2010 годов).
#pragma once
#include "../types.h"

namespace yvak::net::iwn {
bool probe();                       // найти карту, ничего не включая
void startThread();                 // поднять карту в своём потоке
bool present();
const char* name();
const char* status();
bool start();                       // включить заново, ждёт итога
void stop();
void info(void (*out)(const char*));
}
