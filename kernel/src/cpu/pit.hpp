// ЫвакОС - системный таймер (PIT, канал 0).
#pragma once
#include "../types.h"

namespace yvak::pit {

void init(yvak::u32 hz);     // запустить таймер на частоте hz
void tick();                 // вызывается из обработчика IRQ0
yvak::u64 ticks();           // число тиков с запуска
yvak::u32 hz();

} // namespace yvak::pit
