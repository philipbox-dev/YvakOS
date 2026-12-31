// ЫвакОС - простой ядер (mwait в глубокий сон) и частота процессора по загрузке.
#pragma once
#include "../types.h"

namespace yvak::idle {
// idle=hlt, idle=c1, idle=deep в строке загрузчика. Звать до init.
enum class Sleep { AUTO, HLT, LIGHT, DEEP };
void limit(Sleep s);
void init(int cpus);            // один раз на первом ядре, до запуска остальных
[[noreturn]] void loop();       // простой ядра вместо for (;;) hlt
void tick(int cpu, bool busy);  // из тика каждого ядра: учёт загрузки и запись частоты
yvak::u32 currentMhz();         // заданная частота, 0 если регулятора нет
void setPowerSave(bool on);     // лёгкий сон: держать минимальную частоту
}
