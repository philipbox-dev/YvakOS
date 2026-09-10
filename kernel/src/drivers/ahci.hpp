// ЫвакОС - драйвер диска AHCI/SATA (один диск, чтение/запись по секторам).
#pragma once
#include "../types.h"

namespace yvak::ahci {

bool init();                                       // найти HBA и SATA-диск
bool present();
bool readSector(yvak::u32 lba, void* buf);         // 512 байт
bool writeSector(yvak::u32 lba, const void* buf);  // 512 байт

} // namespace yvak::ahci
