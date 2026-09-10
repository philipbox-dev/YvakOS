// ЫвакОС - системные вызовы (int 0x80).
#pragma once
#include "cpu/interrupts.hpp"

namespace yvak::syscall {

void handle(yvak::interrupts::Registers* r);   // диспетчер (вызывается из isr_dispatch)
bool poll(char& c);                            // забрать байт вывода программы (для терминала)

} // namespace yvak::syscall
