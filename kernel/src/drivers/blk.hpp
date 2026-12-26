// ЫвакОС - блочные устройства.

#pragma once
#include "../types.h"

namespace yvak::blk {
enum Kind { K_NONE, K_SATA, K_ATA, K_USB, K_NVME, K_LOOP };
// 0-7 SATA, 8 ATA, 12-15 USB (xHCI), 16-19 USB 2.0 (EHCI/UHCI), 20-27 NVMe, 28-31 образы
constexpr int MAX_DEV = 32, NVME_BASE = 20, LOOP_BASE = 28;

struct Info {
    bool present;
    int  kind;
    yvak::u64 sectors;
    char model[48];
    yvak::u32 gen;
    yvak::u32 native;       // настоящий сектор диска, если он не 512 байт, иначе 0
};

void init();
Info info(int dev);
bool readDev(int dev, yvak::u64 lba, void* buf, yvak::u32 count);
bool writeDev(int dev, yvak::u64 lba, const void* buf, yvak::u32 count);
// Образ диска из файла как ещё один диск, только для чтения. read читает байты образа.
using LoopRead = bool (*)(int slot, yvak::u64 off, void* buf, yvak::u64 n);
int  attachLoop(yvak::u64 bytes, const char* name, LoopRead read);     // номер диска или -1
void detachLoop(int dev);
yvak::u32 generation();
void noteHotplug();

int  systemDev();
void setSystemDev(int dev);
bool systemDevSure();      // диск загрузки опознан по GUID, а не взят первый попавшийся
const char* kindName(int kind);

bool present();
bool read(yvak::u32 lba, void* buf);
bool write(yvak::u32 lba, const void* buf);
bool readMulti(yvak::u32 lba, void* buf, yvak::u32 count);
bool writeMulti(yvak::u32 lba, const void* buf, yvak::u32 count);
const char* kind();
}
