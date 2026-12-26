// ЫвакОС - накопители NVMe (M.2 и другие на шине PCI Express).
#pragma once
#include "../types.h"

namespace yvak::nvme {
constexpr int MAX_DISKS = 8;

bool init();
int  diskCount();
yvak::u64 diskSectors(int i);           // в секторах по 512 байт, какой бы сектор ни был у диска
yvak::u32 diskSector(int i);            // настоящий сектор, 0 если обычный
const char* diskModel(int i);
bool diskRead(int i, yvak::u64 lba, void* buf, yvak::u32 count);
bool diskWrite(int i, yvak::u64 lba, const void* buf, yvak::u32 count);
// Перед выключением: диск дописывает свой кэш и паркуется. Без этого он считает
// отключение аварийным и может потерять последние записи.
void shutdown();
}
