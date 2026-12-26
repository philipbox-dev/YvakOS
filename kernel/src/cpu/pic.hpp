// ЫвакОС - контроллер прерываний 8259 (PIC), перемапленный на 0x20..0x2F.
#pragma once
#include "../types.h"

namespace yvak::pic {
constexpr yvak::u8 OFFSET1 = 0x20;
constexpr yvak::u8 OFFSET2 = 0x28;

void remap();
void eoi(yvak::u8 irq);
void setMask(yvak::u8 irq, bool masked);
}
