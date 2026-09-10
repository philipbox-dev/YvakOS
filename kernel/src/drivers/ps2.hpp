// ЫвакОС - контроллер PS/2 (i8042): инициализация и низкоуровневый доступ.
#pragma once
#include "../types.h"

namespace yvak::ps2 {

void init();                       // включить оба порта, IRQ1/IRQ12, трансляцию
void waitWrite();                  // дождаться готовности к записи
void waitRead();                   // дождаться данных
void writeMouse(yvak::u8 byte);    // отправить байт в порт мыши (с 0xD4)
yvak::u8 read();                   // прочитать из 0x60

} // namespace yvak::ps2
