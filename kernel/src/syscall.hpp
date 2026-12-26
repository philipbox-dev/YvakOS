// ЫвакОС - системные вызовы (int 0x80).
#pragma once
#include "cpu/interrupts.hpp"

namespace yvak::syscall {
void handle(yvak::interrupts::Registers* r);
bool poll(char& c);
}
