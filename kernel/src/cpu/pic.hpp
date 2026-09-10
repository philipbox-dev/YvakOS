// ЫвакОС - контроллер прерываний 8259 (PIC), перемапленный на 0x20..0x2F.
#pragma once
#include "../types.h"

namespace yvak::pic {

constexpr yvak::u8 OFFSET1 = 0x20; // IRQ0..7  -> вектора 0x20..0x27
constexpr yvak::u8 OFFSET2 = 0x28; // IRQ8..15 -> вектора 0x28..0x2F

void remap();
void eoi(yvak::u8 irq);          // подтверждение по номеру IRQ (0..15)
void setMask(yvak::u8 irq, bool masked);

} // namespace yvak::pic
