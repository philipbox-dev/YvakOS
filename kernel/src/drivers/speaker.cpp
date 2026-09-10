// ЫвакОС - реализация PC-пищалки.
#include "speaker.hpp"
#include "../io.h"

namespace yvak::speaker {

using namespace yvak::io;

void silence() { outb(0x61, inb(0x61) & ~0x03); }

void tone(yvak::u32 hz) {
    if (hz == 0) { silence(); return; }
    yvak::u32 div = 1193182u / hz;
    outb(0x43, 0xB6);                      // канал 2, режим 3, lo/hi
    outb(0x42, (yvak::u8)(div & 0xFF));
    outb(0x42, (yvak::u8)((div >> 8) & 0xFF));
    yvak::u8 t = inb(0x61);
    if (!(t & 0x03)) outb(0x61, t | 0x03); // включить ворота + динамик
}

} // namespace yvak::speaker
