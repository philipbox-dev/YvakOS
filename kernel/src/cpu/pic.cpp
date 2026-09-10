// ЫвакОС - реализация 8259 PIC.
#include "pic.hpp"
#include "../io.h"

namespace yvak::pic {

using namespace yvak::io;

namespace {
constexpr u16 PIC1_CMD = 0x20, PIC1_DATA = 0x21;
constexpr u16 PIC2_CMD = 0xA0, PIC2_DATA = 0xA1;
constexpr u8  ICW1_INIT = 0x10, ICW1_ICW4 = 0x01, ICW4_8086 = 0x01;
constexpr u8  EOI = 0x20;
}

void remap() {
    outb(PIC1_CMD, ICW1_INIT | ICW1_ICW4); wait();
    outb(PIC2_CMD, ICW1_INIT | ICW1_ICW4); wait();
    outb(PIC1_DATA, OFFSET1); wait();   // смещение векторов master
    outb(PIC2_DATA, OFFSET2); wait();   // смещение векторов slave
    outb(PIC1_DATA, 0x04); wait();      // slave на линии IRQ2
    outb(PIC2_DATA, 0x02); wait();
    outb(PIC1_DATA, ICW4_8086); wait();
    outb(PIC2_DATA, ICW4_8086); wait();

    outb(PIC1_DATA, 0xFF);             // замаскировать все линии
    outb(PIC2_DATA, 0xFF);            // (нужные размаскируют драйверы)
}

void eoi(u8 irq) {
    if (irq >= 8) outb(PIC2_CMD, EOI);
    outb(PIC1_CMD, EOI);
}

void setMask(u8 irq, bool masked) {
    u16 port = (irq < 8) ? PIC1_DATA : PIC2_DATA;
    u8 bit = irq < 8 ? irq : (irq - 8);
    u8 val = inb(port);
    if (masked) val |= (1 << bit);
    else        val &= ~(1 << bit);
    outb(port, val);
}

} // namespace yvak::pic
