// ЫвакОС - драйвер диска ATA PIO (первичный канал, LBA28 и LBA48).
#pragma once
#include "../types.h"

namespace yvak::ata {
bool init();
bool present();
bool readSector(yvak::u32 lba, void* buf);
bool writeSector(yvak::u32 lba, const void* buf);
// Подряд, до 256 секторов на команду (больше - несколькими командами).
bool readSectors(yvak::u64 lba, yvak::u32 count, void* buf);
bool writeSectors(yvak::u64 lba, yvak::u32 count, const void* buf);
yvak::u64 sectors();
const char* model();
}
