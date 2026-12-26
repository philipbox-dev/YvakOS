// ЫвакОС - реализация контроллера i8042.
#include "ps2.hpp"
#include "../io.h"

namespace yvak::ps2 {
using namespace yvak::io;
using yvak::u8;

namespace {
constexpr u16 DATA = 0x60, STATUS = 0x64, CMD = 0x64;
}

// Контроллера может не быть вовсе (панель Мостех): порт тогда читается как 0xFF, "занят"
// не снимается никогда, и каждая команда ждала до конца счётчика. На живой панели это
// стоило десяти секунд каждой загрузки.
namespace {
constexpr int ABSENT_READS = 64;     // столько 0xFF подряд живой контроллер не отдаёт
constexpr int ABSENT_TIMEOUTS = 3;   // или столько команд подряд он не принял
bool g_absent = false;
int g_timeouts = 0;
}

bool present() { return !g_absent; }

void waitWrite() {
    if (g_absent) return;
    for (int i = 0; i < 100000; ++i) if (!(inb(STATUS) & 0x02)) { g_timeouts = 0; return; }
    if (++g_timeouts >= ABSENT_TIMEOUTS) g_absent = true;
}
void waitRead()  { if (!g_absent) for (int i = 0; i < 100000; ++i) if (inb(STATUS) & 0x01) return; }

u8 read() { return inb(DATA); }

// Пока опрашиваем тачпад, клавиатуру лучше отключить: её байты попадают
// в тот же порт 0x60 и сбивают ответы мыши.
void kbdPort(bool on) {
    waitWrite(); outb(CMD, on ? 0xAE : 0xAD);
}

void writeMouse(u8 byte) {
    waitWrite(); outb(CMD, 0xD4);
    waitWrite(); outb(DATA, byte);
}

void init() {
    int empty = 0;
    while (empty < ABSENT_READS && inb(STATUS) == 0xFF) ++empty;
    if (empty == ABSENT_READS) { g_absent = true; return; }
    waitWrite(); outb(CMD, 0xAD);
    waitWrite(); outb(CMD, 0xA7);

    inb(DATA);

    waitWrite(); outb(CMD, 0x20);
    waitRead();  u8 cfg = inb(DATA);
    cfg |= 0x01;
    cfg |= 0x02;
    cfg |= 0x40;
    waitWrite(); outb(CMD, 0x60);
    waitWrite(); outb(DATA, cfg);

    waitWrite(); outb(CMD, 0xAE);
    waitWrite(); outb(CMD, 0xA8);
}
}
// 21 век
