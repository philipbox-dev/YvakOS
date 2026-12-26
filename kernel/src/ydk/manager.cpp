#include "loader.hpp"
#include "../cpu/pit.hpp"
#include "../drivers/pci.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../mem/vmm.hpp"

namespace yvak::ydk {
namespace {
// Только при загрузке, до запуска SMP. Модули живут до выключения.
alignas(4096) u8 arena[512*1024];
usize used;
YvDriver drivers[16];
usize count;

void log(const char* msg) { klog::f("ydk: %s\n", msg); }
u64 uptime() { return pit::ticks()*1000/pit::hz(); }
u32 config(const YvPciDevice* d, u8 offset) {
    if (offset & 3) return 0xffffffff;
    return pci::read32(d->bus, d->slot, d->function, offset);
}
constexpr YvApi api = {YV_ABI, sizeof(YvApi), log, uptime, config};
}

void loadBootDriver(const u8* file, usize size) {
    if (count == sizeof(drivers)/sizeof(*drivers)) { log("registry full"); return; }
    Image image{};
    if (const char* error = link(file, size, arena+used, sizeof(arena)-used, image)) {
        klog::f("ydk: rejected: %s\n", error);
        return;
    }
    const YvDriver& d = image.driver;
    for (usize i = 0; i < count; ++i)
        if (!strcmp(drivers[i].name, d.name)) { log("duplicate driver"); return; }
    if (!vmm::sealModule(arena+used, image.codeBytes, image.used)) {
        log("module page protection failed");
        return;
    }
    used += image.used;
    drivers[count++] = d;
    klog::f("ydk: loaded %s ABI %u\n", d.name, d.abi);
    // На этом этапе драйверы только наблюдают устройства, владение не передаётся.
    static pci::Device found[256];
    int n = pci::findAll(d.class_code, d.subclass, 0xff, found, 256);
    int matched = 0;
    for (int i = 0; i < n; ++i) {
        const auto& p = found[i];
        if ((d.vendor != YV_ANY_ID && d.vendor != p.vendor) ||
            (d.device != YV_ANY_ID && d.device != p.device)) continue;
        YvPciDevice dev{p.vendor, p.device, p.bus, p.slot, p.func, p.classCode, p.subclass, p.progif};
        ++matched;
        int result = d.probe(&api, &dev);
        klog::f("ydk: %s %04x:%04x probe=%d\n", d.name, p.vendor, p.device, result);
    }
    if (!matched) klog::f("ydk: %s no matching PCI device\n", d.name);
}
}
