// ЫвакОС - набор векторных (растрированных на хосте) иконок YKI1.
#pragma once
#include "types.h"

namespace yvak::icon {
enum Id {
    TERMINAL, USB, FOLDER, CPU, HELP, INFO, CLOCK, IMAGE, NOTE, TYPE,
    GEAR, CODE, BRACES, TASKS,
    FILE_GENERIC,
    POWER, REBOOT,
    MINIMIZE, MAXIMIZE, RESTORE, CLOSE,
    COUNT
};

bool init();
yvak::u32 baseSize();

void blit(Id id, yvak::u64 x, yvak::u64 y, yvak::u32 size, yvak::u32 colorPacked);
}
