// ЫвакОС - выбор блочного устройства: фиксированный диск (AHCI/ATA) или загрузочная
// USB-флешка (xHCI mass storage). USB появляется позже AHCI/ATA (энумерация USB), поэтому
// его наличие проверяем динамически.
#include "blk.hpp"
#include "ahci.hpp"
#include "ata.hpp"
#include "xhci.hpp"

namespace yvak::blk {

namespace { enum Kind { NONE, AHCI, ATA }; Kind g_kind = NONE; }

void init() {
    if (ahci::init())      g_kind = AHCI;
    else if (ata::init())  g_kind = ATA;
    else                   g_kind = NONE;
}

bool present() {
    if (g_kind != NONE) return true;
    return xhci::usbDiskPresent();      // загрузочная USB-флешка
}

bool read(yvak::u32 lba, void* buf) {
    if (g_kind == AHCI) return ahci::readSector(lba, buf);
    if (g_kind == ATA)  return ata::readSector(lba, buf);
    if (xhci::usbDiskPresent()) return xhci::usbRead(lba, buf, 1);
    return false;
}
bool write(yvak::u32 lba, const void* buf) {
    if (g_kind == AHCI) return ahci::writeSector(lba, buf);
    if (g_kind == ATA)  return ata::writeSector(lba, buf);
    if (xhci::usbDiskPresent()) return xhci::usbWrite(lba, buf, 1);
    return false;
}

// Мультисекторные операции: на USB - одним обменом (быстро), иначе - посекторно.
bool readMulti(yvak::u32 lba, void* buf, yvak::u32 count) {
    if (g_kind == NONE && xhci::usbDiskPresent()) return xhci::usbRead(lba, buf, count);
    yvak::u8* p = static_cast<yvak::u8*>(buf);
    for (yvak::u32 i = 0; i < count; ++i) if (!read(lba + i, p + i * 512)) return false;
    return true;
}
bool writeMulti(yvak::u32 lba, const void* buf, yvak::u32 count) {
    if (g_kind == NONE && xhci::usbDiskPresent()) return xhci::usbWrite(lba, buf, count);
    const yvak::u8* p = static_cast<const yvak::u8*>(buf);
    for (yvak::u32 i = 0; i < count; ++i) if (!write(lba + i, p + i * 512)) return false;
    return true;
}

const char* kind() {
    if (g_kind == AHCI) return "AHCI";
    if (g_kind == ATA)  return "ATA";
    if (xhci::usbDiskPresent()) return "USB";
    return "нет";
}

} // namespace yvak::blk
