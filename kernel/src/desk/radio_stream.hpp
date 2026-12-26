// ЫвакОС - Радиоточка: приём интернет-станции (Icecast, MP3) и шум эфира.
//
// Один поток держит связь и складывает звук в кольцо, второй разбирает MP3 и кормит
// микшер. Окно только смотрит на состояние, поэтому сеть его не тормозит.
#pragma once
#include "../types.h"

namespace yvak::desk::radio {
enum State : u8 { ST_OFF, ST_CONNECT, ST_BUFFER, ST_PLAY, ST_ERROR };

void tune(const char* url);      // включить станцию
void off();
State state();
const char* error();             // понятными словами, если ST_ERROR
// Что играет: название из потока в UTF-8. Растёт serial, когда название сменилось.
int  title(char* out, int cap);
int  kbps();
int  buffered();                 // сколько процентов запаса накоплено

// Шипение и свист между станциями, пока крутят ручку. level 0..100, whistle в герцах.
void noise(int level, int whistleHz);
}
