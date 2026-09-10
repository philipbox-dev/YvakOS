// ЫвакОС - доступ к PCI (конфигурационное пространство через 0xCF8/0xCFC).
#pragma once
#include "../types.h"

namespace yvak::pci {

struct Device {
    yvak::u8 bus = 0, slot = 0, func = 0;
    yvak::u16 vendor = 0xFFFF, device = 0;
    yvak::u8 classCode = 0, subclass = 0, progif = 0;
    bool valid = false;
};

yvak::u32 read32(yvak::u8 bus, yvak::u8 slot, yvak::u8 func, yvak::u8 off);
void write32(yvak::u8 bus, yvak::u8 slot, yvak::u8 func, yvak::u8 off, yvak::u32 v);

// Найти первое устройство заданного класса/подкласса (progif=0xFF - любой).
Device find(yvak::u8 classCode, yvak::u8 subclass, yvak::u8 progif = 0xFF);

// Найти ВСЕ устройства заданного класса/подкласса (до max). Возвращает количество.
int findAll(yvak::u8 classCode, yvak::u8 subclass, yvak::u8 progif,
            Device* out, int max);

yvak::u64 bar(const Device& d, int index);   // базовый адрес BAR (учёт 64-бит)
void enableBusMaster(const Device& d);

} // namespace yvak::pci
