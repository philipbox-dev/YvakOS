#include <yvak/driver.h>

// Наблюдатель PCI, не меняет конфигурацию устройства.
static int probe(const YvApi *api, const YvPciDevice *dev) {
    if (api->abi != YV_ABI || api->size < sizeof(YvApi)) return -1;
    uint32_t id = api->pci_read32(dev, 0);
    if (id != ((uint32_t)dev->device << 16 | dev->vendor)) return -1;
    api->log("hostbridge: PCI ID OK");
    return 0;
}

YV_DRIVER = {
    .abi = YV_ABI, .size = sizeof(YvDriver), .name = "hostbridge",
    .vendor = YV_ANY_ID, .device = YV_ANY_ID,
    .class_code = 0x06, .subclass = 0x00,
    .probe = probe,
};
