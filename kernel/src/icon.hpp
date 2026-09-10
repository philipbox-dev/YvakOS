// ЫвакОС - набор векторных (растрированных на хосте) иконок YKI1.
#pragma once
#include "types.h"

namespace yvak::icon {

// Порядок ДОЛЖЕН совпадать с ICONS в tools/geniconset.py.
enum Id {
    // 1:1 с App enum (kAppName/App в gui.cpp), APP_COUNT = 14:
    TERMINAL, USB, FOLDER, CPU, HELP, INFO, CLOCK, IMAGE, NOTE, TYPE,
    GEAR, CODE, BRACES, TASKS,
    FILE_GENERIC,                        // документ-заглушка в файловом менеджере
    POWER, REBOOT,                        // кнопки выключения/перезагрузки
    MINIMIZE, MAXIMIZE, RESTORE, CLOSE,   // управление окном
    COUNT
};

bool init();             // разобрать встроенный YKI1
yvak::u32 baseSize();    // сторона квадрата-исходника в пикселях (обычно 48)

// Отрисовать иконку id размером size x size в (x,y), покрашенную в colorPacked
// (уже упакованный цвет, см. fb::pack/packHex), альфа-блендинг через fb::blendPixel.
// Уменьшение из baseSize() делается nearest-neighbour (иконки остаются чёткими).
void blit(Id id, yvak::u64 x, yvak::u64 y, yvak::u32 size, yvak::u32 colorPacked);

} // namespace yvak::icon
