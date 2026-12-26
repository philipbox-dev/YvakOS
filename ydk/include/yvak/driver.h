#pragma once
#include <stdint.h>

// YDK v1, x86-64 System V. Дополнения к таблице функций идут в конец.
#define YV_ABI 1u
#define YV_ANY_ID 0xffffu

typedef struct {
    uint16_t vendor, device;
    uint8_t bus, slot, function, class_code, subclass, prog_if;
} YvPciDevice;

typedef struct {
    uint32_t abi, size;
    void (*log)(const char *message);
    uint64_t (*uptime_ms)(void);
    uint32_t (*pci_read32)(const YvPciDevice *dev, uint8_t offset);
} YvApi;

// dev действителен только во время probe. Ноль означает успех.
typedef int (*YvProbe)(const YvApi *api, const YvPciDevice *dev);
typedef struct {
    uint32_t abi, size;
    char name[32];
    uint16_t vendor, device;
    uint8_t class_code, subclass;
    uint16_t reserved;
    YvProbe probe;
} YvDriver;

#define YV_DRIVER static const YvDriver yv_driver __attribute__((used, section(".yvdrv")))
