// ЫвакОС - блочное устройство: AHCI (если есть), иначе ATA PIO.
#pragma once
#include "../types.h"

namespace yvak::blk {

void init();
bool present();
bool read(yvak::u32 lba, void* buf);
bool write(yvak::u32 lba, const void* buf);
bool readMulti(yvak::u32 lba, void* buf, yvak::u32 count);       // count секторов подряд
bool writeMulti(yvak::u32 lba, const void* buf, yvak::u32 count);
const char* kind();   // "AHCI" / "ATA" / "нет"

} // namespace yvak::blk
