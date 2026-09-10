// ЫвакОС - прерывания: IDT, диспетчер, регистрация обработчиков.
#pragma once
#include "../types.h"

namespace yvak::interrupts {

// Состояние процессора, сохранённое при входе в прерывание.
// Порядок полей строго соответствует пушам в isr.S.
struct [[gnu::packed]] Registers {
    yvak::u64 rax, rbx, rcx, rdx, rsi, rdi, rbp;
    yvak::u64 r8, r9, r10, r11, r12, r13, r14, r15;
    yvak::u64 vector, error_code;       // запушены заглушкой
    yvak::u64 rip, cs, rflags, rsp, ss; // запушены процессором
};

using Handler = void (*)(Registers*);

void init();                                  // настроить IDT, загрузить
void registerHandler(yvak::u8 vector, Handler h);
void enable();                                // sti
void disable();                               // cli

} // namespace yvak::interrupts
