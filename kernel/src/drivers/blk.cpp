// ЫвакОС - реестр блочных устройств (см. blk.hpp).
#include "blk.hpp"
#include "ahci.hpp"
#include "ata.hpp"
#include "xhci.hpp"
#include "usb2.hpp"
#include "nvme.hpp"
#include "../lib/string.h"

namespace yvak::blk {
using namespace yvak;

namespace {
constexpr int ATA_DEV = 8, USB_BASE = 12, USB2_BASE = 16;
int g_system = -1;
volatile u32 g_gen = 1;
volatile int g_lock = 0;

struct Lock {
    Lock() { for (;;) { int v = 1; asm volatile("xchg %0,%1" : "+r"(v), "+m"(g_lock)); if (!v) break; asm volatile("pause"); } }
    ~Lock() { asm volatile("" ::: "memory"); g_lock = 0; }
};

struct Loop { LoopRead read = nullptr; u64 bytes = 0; u32 gen = 0; char name[48] = {}; };
Loop g_loop[MAX_DEV - LOOP_BASE];

bool isNvme(int dev) { return dev >= NVME_BASE && dev < LOOP_BASE && dev - NVME_BASE < nvme::diskCount(); }
Loop* loopAt(int dev) { return dev >= LOOP_BASE && dev < MAX_DEV && g_loop[dev - LOOP_BASE].read ? &g_loop[dev - LOOP_BASE] : nullptr; }

void copyModel(char* d, const char* s) { int k = 0; for (; s[k] && k < 47; ++k) d[k] = s[k]; d[k] = 0; }
}

void init() {
    ahci::init();
    nvme::init();
    if (!ahci::present()) ata::init();
}

Info info(int dev) {
    Info r{};
    if (dev >= 0 && dev < ahci::diskCount() && dev < ATA_DEV) {
        r.present = true; r.kind = K_SATA; r.sectors = ahci::diskSectors(dev); r.gen = 1;
        copyModel(r.model, ahci::diskModel(dev));
    } else if (dev == ATA_DEV && ata::present()) {
        r.present = true; r.kind = K_ATA; r.sectors = ata::sectors(); r.gen = 1;
        copyModel(r.model, ata::model());
    } else if (dev >= USB2_BASE && dev < NVME_BASE && usb2::diskAt(dev - USB2_BASE)) {
        int u = dev - USB2_BASE;
        r.present = true; r.kind = K_USB; r.sectors = usb2::diskBlocks(u); r.gen = usb2::diskGen(u);
        char m[48]; int k = 0;
        for (const char* c = usb2::diskVendor(u); *c && k < 20; ++c) m[k++] = *c;
        if (k) m[k++] = ' ';
        for (const char* c = usb2::diskProduct(u); *c && k < 46; ++c) m[k++] = *c;
        m[k] = 0;
        copyModel(r.model, k ? m : "USB-накопитель");
    } else if (dev >= USB_BASE && dev < USB2_BASE && xhci::usbDiskAt(dev - USB_BASE)) {
        int u = dev - USB_BASE;
        r.present = true; r.kind = K_USB; r.sectors = xhci::usbDiskBlocks(u); r.gen = xhci::usbDiskGen(u);
        char m[48]; int k = 0;
        for (const char* c = xhci::usbDiskVendor(u); *c && k < 20; ++c) m[k++] = *c;
        if (k) m[k++] = ' ';
        for (const char* c = xhci::usbDiskProduct(u); *c && k < 46; ++c) m[k++] = *c;
        m[k] = 0;
        copyModel(r.model, k ? m : "USB-накопитель");
    } else if (isNvme(dev)) {
        r.present = true; r.kind = K_NVME; r.sectors = nvme::diskSectors(dev - NVME_BASE); r.gen = 1;
        r.native = nvme::diskSector(dev - NVME_BASE);
        copyModel(r.model, nvme::diskModel(dev - NVME_BASE));
    } else if (const Loop* l = loopAt(dev)) {
        r.present = true; r.kind = K_LOOP; r.sectors = l->bytes / 512; r.gen = l->gen;
        copyModel(r.model, l->name);
    }
    return r;
}

bool readDev(int dev, u64 lba, void* buf, u32 count) {
    if (!count) return true;
    if (dev >= USB2_BASE && dev < NVME_BASE) {
        if (lba + count > 0xFFFFFFFFull) return false;
        return usb2::diskRead(dev - USB2_BASE, (u32)lba, buf, count);
    }
    if (dev >= USB_BASE && dev < USB2_BASE) {
        if (lba + count > 0xFFFFFFFFull) return false;
        return xhci::usbDiskRead(dev - USB_BASE, (u32)lba, buf, count);
    }
    if (isNvme(dev)) return nvme::diskRead(dev - NVME_BASE, lba, buf, count);
    if (const Loop* lp = loopAt(dev)) {
        if (lba > lp->bytes / 512 || count > lp->bytes / 512 - lba) return false;
        return lp->read(dev - LOOP_BASE, lba * 512, buf, (u64)count * 512);
    }
    Lock l;
    if (dev >= 0 && dev < ahci::diskCount() && dev < ATA_DEV) return ahci::diskRead(dev, lba, buf, count);
    if (dev == ATA_DEV && ata::present()) return ata::readSectors(lba, count, buf);
    return false;
}

bool writeDev(int dev, u64 lba, const void* buf, u32 count) {
    if (!count) return true;
    if (dev >= USB2_BASE && dev < NVME_BASE) {
        if (lba + count > 0xFFFFFFFFull) return false;
        return usb2::diskWrite(dev - USB2_BASE, (u32)lba, buf, count);
    }
    if (dev >= USB_BASE && dev < USB2_BASE) {
        if (lba + count > 0xFFFFFFFFull) return false;
        return xhci::usbDiskWrite(dev - USB_BASE, (u32)lba, buf, count);
    }
    if (isNvme(dev)) return nvme::diskWrite(dev - NVME_BASE, lba, buf, count);
    if (dev >= LOOP_BASE) return false;
    Lock l;
    if (dev >= 0 && dev < ahci::diskCount() && dev < ATA_DEV) return ahci::diskWrite(dev, lba, buf, count);
    if (dev == ATA_DEV && ata::present()) return ata::writeSectors(lba, count, buf);
    return false;
}

int attachLoop(u64 bytes, const char* name, LoopRead read) {
    for (Loop& l : g_loop) {
        if (l.read) continue;
        l.bytes = bytes & ~511ull;
        ++l.gen;
        copyModel(l.name, name);
        l.read = read;
        noteHotplug();
        return LOOP_BASE + (int)(&l - g_loop);
    }
    return -1;
}
void detachLoop(int dev) { if (Loop* l = loopAt(dev)) { l->read = nullptr; noteHotplug(); } }

u32 generation() { return g_gen; }
void noteHotplug() { g_gen = g_gen + 1; }

int systemDev() {
    if (g_system >= 0) return info(g_system).present ? g_system : -1;

    for (int d = 0; d < LOOP_BASE; ++d) if (info(d).present) return d;
    return -1;
}
void setSystemDev(int dev) { g_system = dev; }
bool systemDevSure() { return g_system >= 0; }

const char* kindName(int k) {
    switch (k) { case K_SATA: return "SATA"; case K_ATA: return "ATA"; case K_USB: return "USB"; case K_NVME: return "NVMe"; case K_LOOP: return "образ"; default: return "нет"; }
}

bool present() { return systemDev() >= 0; }
bool read(u32 lba, void* buf) { return readDev(systemDev(), lba, buf, 1); }
bool write(u32 lba, const void* buf) { return writeDev(systemDev(), lba, buf, 1); }
bool readMulti(u32 lba, void* buf, u32 count) { return readDev(systemDev(), lba, buf, count); }
bool writeMulti(u32 lba, const void* buf, u32 count) { return writeDev(systemDev(), lba, buf, count); }
const char* kind() { int d = systemDev(); return d < 0 ? "нет" : kindName(info(d).kind); }
}
