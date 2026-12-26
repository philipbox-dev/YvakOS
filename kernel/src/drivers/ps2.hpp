// ЫвакОС - контроллер PS/2 (i8042): инициализация и низкоуровневый доступ.
#pragma once
#include "../types.h"

namespace yvak::ps2 {
void init();
// Есть ли контроллер i8042. Без него опрашивать мышь и клавиатуру PS/2 незачем.
bool present();
void waitWrite();
void waitRead();
void writeMouse(yvak::u8 byte);
yvak::u8 read();
void kbdPort(bool on);
}
