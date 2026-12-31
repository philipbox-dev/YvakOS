// ЫвакОС - адаптеры Wi-Fi на USB: что даёт им драйвер USB и чем они отвечают.
// Все вызовы идут из потока, владеющего контроллером USB. Адаптер в системе один.
#pragma once
#include "../types.h"

namespace yvak::net::usbwifi {
struct Transport {
    void* context;
    bool (*control)(void*, u8 type, u8 request, u16 value, u16 index, void* data, u16 length);
    bool (*send)(void*, const u8* data, int length);
};
struct Driver {
    const char* name;
    bool (*match)(u16 vendor, u16 product);
    bool (*attach)(const Transport& io);
    void (*detach)();
    void (*receive)(const u8* data, int length);
    void (*service)();
    const char* (*status)();
};
const Driver* find(u16 vendor, u16 product);
}
