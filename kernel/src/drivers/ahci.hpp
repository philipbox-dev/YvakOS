// ЫвакОС - контроллер SATA AHCI: все подключённые диски.
#pragma once
#include "../types.h"

namespace yvak::ahci {
constexpr int MAX_DISKS = 8;

bool init();
bool present();
int  diskCount();
yvak::u64 diskSectors(int i);
const char* diskModel(int i);
bool diskRead(int i, yvak::u64 lba, void* buf, yvak::u32 count);
bool diskWrite(int i, yvak::u64 lba, const void* buf, yvak::u32 count);

bool readSector(yvak::u32 lba, void* buf);
bool writeSector(yvak::u32 lba, const void* buf);
}
