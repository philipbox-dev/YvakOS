#pragma once
#include "../types.h"
namespace yvak::net::rt3070 {
// Все обращения к железу идут из потока, владеющего xHCI.
struct Transport {
    void* context;
    bool (*control)(void*, u8 type, u8 request, u16 value, u16 index, void* data, u16 length);
    bool (*send)(void*, const u8* data, int length);
};
bool attach(const Transport& io);
void detach();
void receive(const u8* data, int length);
void service();
bool present();
const char* status();
}
