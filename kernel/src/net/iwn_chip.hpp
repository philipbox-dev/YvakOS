// ЫвакОС - чип Intel WiFi Link 5100/5300: прошивка, очереди, команды. Без PCI и потоков,
// поэтому проверяется на хосте с поддельным чипом (tests/test_iwn.cpp).
#pragma once
#include "station.hpp"

namespace yvak::net::iwn {
struct Bus {
    u32 (*read)(u32 reg) = nullptr;
    void (*write)(u32 reg, u32 value) = nullptr;
    void* (*dma)(int bytes, u64& phys) = nullptr;   // обнулённая память, выровненная по странице
    void (*delay)(int us) = nullptr;
    bool l0s = false, l1 = false;                   // чем разрешено экономить шине
};
struct Stats { u32 received = 0, bad = 0, sent = 0, failed = 0, retries = 0, restarts = 0; int mbps10 = 0, noise = 0, celsius = 0; };

bool attach(const Bus& bus, const u8* firmware, int size, u8 mac[6]);
bool startChip();                                       // загрузить прошивку и настроить
void stopChip();
bool running();
bool radioAllowed();                                // переключатель на корпусе
Radio radio();                                      // для Station
int  receive(void (*heard)(u8* frame, int length, int dbm), int most);
bool service();                                     // false: прошивка упала или передача встала
const char* error();
const char* model();
bool has5GHz();
int channel();
Stats stats();
}
