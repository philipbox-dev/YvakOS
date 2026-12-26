// ЫвакОС - прерывания: IDT, диспетчер, регистрация обработчиков.
#pragma once
#include "../types.h"

namespace yvak::interrupts {
struct [[gnu::packed]] Registers {
    yvak::u64 rax, rbx, rcx, rdx, rsi, rdi, rbp;
    yvak::u64 r8, r9, r10, r11, r12, r13, r14, r15;
    yvak::u64 vector, error_code;
    yvak::u64 rip, cs, rflags, rsp, ss;
};

using Handler = void (*)(Registers*);

void init();
void registerHandler(yvak::u8 vector, Handler h);
void reloadIdt();
void enable();

[[noreturn]] void panicReason(Registers* r, const char* reason);
void disable();
}
