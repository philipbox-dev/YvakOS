// ЫвакОС - управление питанием: перезагрузка и выключение (ACPI S5).
#pragma once
#include "types.h"

namespace yvak::power {

void init(yvak::u64 rsdpPhys);   // разобрать ACPI (RSDP от Limine), найти FADT/_S5
[[noreturn]] void reboot();      // перезагрузка (ACPI reset / контроллер 8042 / тройная ошибка)
[[noreturn]] void shutdown();    // выключение (ACPI S5, с запасными путями для эмуляторов)

} // namespace yvak::power
