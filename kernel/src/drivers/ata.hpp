// ЫвакОС - драйвер диска ATA PIO (первичный канал, LBA28).
#pragma once
#include "../types.h"

namespace yvak::ata {

bool init();                                       // обнаружить диск (IDENTIFY)
bool present();
bool readSector(yvak::u32 lba, void* buf);         // 512 байт
bool writeSector(yvak::u32 lba, const void* buf);  // 512 байт

} // namespace yvak::ata
