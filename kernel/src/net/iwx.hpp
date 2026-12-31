// ЫвакОС - Wi-Fi Intel Wi-Fi 6 AX201 (8086:51f1).
#pragma once
#include "../types.h"

namespace yvak::net::iwx {
bool probe();                       // найти карту, ничего не включая
void startThread();                 // поднять карту в своём потоке
bool present();
const char* name();
const char* status();
bool start();                       // включить заново, ждёт итога
void stop();
void info(void (*out)(const char*));
}
