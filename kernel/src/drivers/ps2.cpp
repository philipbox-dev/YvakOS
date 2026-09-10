// ЫвакОС - реализация контроллера i8042.
#include "ps2.hpp"
#include "../io.h"

namespace yvak::ps2 {

using namespace yvak::io;
using yvak::u8;

namespace {
constexpr u16 DATA = 0x60, STATUS = 0x64, CMD = 0x64;
}

void waitWrite() { for (int i = 0; i < 100000; ++i) if (!(inb(STATUS) & 0x02)) return; }
void waitRead()  { for (int i = 0; i < 100000; ++i) if (inb(STATUS) & 0x01) return; }

u8 read() { return inb(DATA); }

void writeMouse(u8 byte) {
    waitWrite(); outb(CMD, 0xD4);     // следующий байт - в порт мыши
    waitWrite(); outb(DATA, byte);
}

void init() {
    // Отключить оба порта.
    waitWrite(); outb(CMD, 0xAD);
    waitWrite(); outb(CMD, 0xA7);

    // Сбросить выходной буфер.
    inb(DATA);

    // Прочитать конфигурацию.
    waitWrite(); outb(CMD, 0x20);
    waitRead();  u8 cfg = inb(DATA);
    cfg |= 0x01;   // IRQ1 (клавиатура)
    cfg |= 0x02;   // IRQ12 (мышь)
    cfg |= 0x40;   // трансляция в scancode set 1
    waitWrite(); outb(CMD, 0x60);
    waitWrite(); outb(DATA, cfg);

    // Включить оба порта.
    waitWrite(); outb(CMD, 0xAE);
    waitWrite(); outb(CMD, 0xA8);
}

} // namespace yvak::ps2
