// ЫвакОС - выбор драйвера для карты Wi-Fi, которая стоит в компьютере.
#include "wificard.hpp"
#include "ath9k.hpp"
#include "iwn.hpp"
#include "iwx.hpp"
#include "../sched/sched.hpp"

namespace yvak::net::wificard {
namespace {
struct Driver {
    bool (*probe)(); void (*startThread)(); bool (*present)(); const char* (*name)(); const char* (*status)();
    bool (*start)(); void (*stop)(); void (*info)(void (*)(const char*));
};
constexpr Driver DRIVERS[] = {
    { ath9k::probe, ath9k::startThread, ath9k::present, ath9k::name, ath9k::status, ath9k::start, ath9k::stop, ath9k::info },
    { iwn::probe, iwn::startThread, iwn::present, iwn::name, iwn::status, iwn::start, iwn::stop, iwn::info },
    { iwx::probe, iwx::startThread, iwx::present, iwx::name, iwx::status, iwx::start, iwx::stop, iwx::info },
};
constexpr int PCI_COMMAND = 4;
const Driver* found() { for (const Driver& d : DRIVERS) if (d.present()) return &d; return nullptr; }
}

void probe() { for (const Driver& d : DRIVERS) d.probe(); }
void startThread() { for (const Driver& d : DRIVERS) d.startThread(); }
bool present() { return found() != nullptr; }
const char* name() { const Driver* d = found(); return d ? d->name() : "нет"; }
const char* status() { const Driver* d = found(); return d ? d->status() : "карты нет"; }
bool start() { const Driver* d = found(); return d && d->start(); }
void stop() { if (const Driver* d = found()) d->stop(); }
void info(void (*out)(const char*)) { if (const Driver* d = found()) d->info(out); }

// Питание D0 и никакого сна шины: с ASPM карты Wi-Fi на части ноутбуков перестают отвечать.
void keepAwake(const pci::Device& d) {
    constexpr u8 POWER = 0x01, EXPRESS = 0x10;
    if (!(pci::read32(d.bus, d.slot, d.func, PCI_COMMAND) >> 16 & 0x10)) return;
    u8 at = (u8)(pci::read32(d.bus, d.slot, d.func, 0x34) & 0xfc);
    for (int i = 0; at >= 0x40 && i < 48; ++i) {
        const u32 head = pci::read32(d.bus, d.slot, d.func, at);
        const int reg = at + ((head & 0xff) == POWER ? 4 : 0x10);
        if ((head & 0xff) == POWER || (head & 0xff) == EXPRESS) {
            const u32 v = pci::read32(d.bus, d.slot, d.func, (u8)reg);
            // Верхняя половина - состояние, единица там сбрасывает бит, поэтому пишем нули.
            if (v & 3) { pci::write32(d.bus, d.slot, d.func, (u8)reg, v & 0xfffc); sched::nap(10); }
        }
        at = (u8)(head >> 8 & 0xfc);
    }
}
}
