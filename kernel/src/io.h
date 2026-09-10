// ЫвакОС - доступ к портам ввода-вывода (x86).
#pragma once
#include "types.h"

namespace yvak::io {

inline yvak::u8 inb(yvak::u16 port) {
    yvak::u8 v;
    asm volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
inline void outb(yvak::u16 port, yvak::u8 v) {
    asm volatile("outb %0, %1" : : "a"(v), "Nd"(port));
}
inline yvak::u16 inw(yvak::u16 port) {
    yvak::u16 v;
    asm volatile("inw %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
inline void outw(yvak::u16 port, yvak::u16 v) {
    asm volatile("outw %0, %1" : : "a"(v), "Nd"(port));
}
inline yvak::u32 inl(yvak::u16 port) {
    yvak::u32 v;
    asm volatile("inl %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
inline void outl(yvak::u16 port, yvak::u32 v) {
    asm volatile("outl %0, %1" : : "a"(v), "Nd"(port));
}
// Короткая задержка через запись в неиспользуемый порт.
inline void wait() {
    asm volatile("outb %%al, $0x80" : : "a"(0));
}

} // namespace yvak::io
