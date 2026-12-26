// ЫвакОС - PC-пищалка (PIT канал 2 + порт 0x61).
#pragma once
#include "../types.h"
namespace yvak::speaker {
void tone(yvak::u32 hz);
void silence();
}
