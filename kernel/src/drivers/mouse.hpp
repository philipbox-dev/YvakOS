// ЫвакОС - драйвер мыши PS/2 с поддержкой абсолютного режима (VMMouse).
#pragma once
#include "../types.h"

namespace yvak::mouse {

// Относительное смещение (обычная PS/2-мышь, нужен захват окна в QEMU).
struct Delta {
    yvak::i32 dx = 0;
    yvak::i32 dy = 0;
    yvak::i32 dz = 0;   // колесо (>0 вверх, <0 вниз)
    bool left = false, right = false, middle = false;
};

// Абсолютные координаты (VMMouse): x,y в диапазоне 0..65535.
struct Abs {
    yvak::i32 x = 0;
    yvak::i32 y = 0;
    yvak::i32 dz = 0;   // колесо
    bool left = false, right = false, middle = false;
};

void init();                  // включает мышь и (если есть) абсолютный режим
void injectRel(yvak::i32 dx, yvak::i32 dy, yvak::i32 dz, bool l, bool r, bool mid); // от USB-мыши
// USB-мышь выдернули: попробовать снова встать в абсолютный режим (VMMouse).
void rearmAbsolute();

bool absolute();              // true, если активен VMMouse (абсолютные координаты)
bool poll(Delta& out);        // относительное смещение (для обычного режима)
bool pollAbs(Abs& out);       // абсолютные координаты (для VMMouse)

} // namespace yvak::mouse
