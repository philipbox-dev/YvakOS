// ЫвакОС - карта Wi-Fi внутри компьютера, какая бы ни стояла: Atheros или Intel.
// Этим пользуются команда wifi, Настройки и Проверка оборудования.
#pragma once
#include "../types.h"
#include "../drivers/pci.hpp"

namespace yvak::net::wificard {
void probe();                       // найти карту, ничего не включая
void startThread();                 // поднять карту в своём потоке
bool present();
const char* name();
const char* status();
bool start();                       // включить заново, ждёт итога
void stop();
void info(void (*out)(const char*));
void keepAwake(const pci::Device& d);
}
