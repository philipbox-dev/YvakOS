// ЫвакОС - микрофон для всех: Диктофон, браузер (getUserMedia), программы Linux.
// Источник один на систему: USB-микрофон (fifine и прочие UAC1), если воткнут, иначе
// вход HDA. Выход всегда моно 16 бит 48 кГц. Читателей несколько, у каждого своя позиция.
#pragma once
#include "../types.h"

namespace yvak::audio::mic {
bool available();
const char* name();

// Читатель: открыть, читать, закрыть. -1 - микрофона нет или все места заняты.
int  open();
void close(int id);
u32  read(int id, i16* out, u32 max);
u32  pending(int id);              // сколько отсчётов уже ждёт
u32  peak();                       // пик с прошлого вызова, 0..32767 (для индикатора)

// От драйвера USB: пакет с устройства как есть.
void usbAttach(const char* devName, u32 rate, int channels, int bytes);
void usbDetach();
void usbPush(const u8* data, u32 bytes);
}
