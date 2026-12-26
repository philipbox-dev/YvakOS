// ЫвакОС - системный таймер (PIT, канал 0).
#pragma once
#include "../types.h"

namespace yvak::pit {
void init(yvak::u32 hz);
void tick();
yvak::u64 ticks();
yvak::u32 hz();
// Вызывается из прерывания таймера, поэтому ни памяти, ни плавающей точки там быть не должно.
using Hook = void (*)(yvak::u64 now);
void setHook(Hook hook);
// Идут ли тики. На новых платах Intel 8254 бывает выключен ради экономии (8254 clock
// gating), и тогда прерываний таймера нет вовсе. Ждёт не дольше maxMs по таймеру ACPI
// или по частоте TSC из CPUID; сами тики для этого не нужны.
bool alive(yvak::u32 maxMs);
// Короткая пауза без тиков (для запуска до того, как появится таймер).
void spinMs(yvak::u32 ms);
}
