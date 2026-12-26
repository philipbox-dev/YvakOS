// ЫвакОС - драйвер мыши PS/2: VMMouse, тачпады ALPS (v7, v3 Rushmore) и Synaptics.
#pragma once
#include "../types.h"

namespace yvak::mouse {
struct Delta {
    yvak::i32 dx = 0;
    yvak::i32 dy = 0;
    yvak::i32 dz = 0;
    bool left = false, right = false, middle = false;
};

struct Abs {
    yvak::i32 x = 0;
    yvak::i32 y = 0;
    yvak::i32 dz = 0;
    bool left = false, right = false, middle = false;
};

void init();
void injectRel(yvak::i32 dx, yvak::i32 dy, yvak::i32 dz, bool l, bool r, bool mid);
// HID может исчезнуть между двумя отчётами, поэтому его нажатые кнопки нужно
// отпустить программно при отключении устройства.
void resetUsbState();

void rearmAbsolute();
void setNative(bool on);

bool absolute();
bool poll(Delta& out);
bool pollAbs(Abs& out);

struct Info {
    int id = -1;
    bool wheel = false;
    bool abs = false;
    bool alps = false;
    bool synaptics = false;
    yvak::u8 synId[3] = {0, 0, 0};    // ответ на опознание: младшая версия, 0x47, модель|старшая
    yvak::u8 synCap[3] = {0, 0, 0};   // возможности: 0x80 в [0] - есть режим W, 0x80 в [2] - сквозной порт
    bool native = false;
    yvak::u8 proto = 0;
    yvak::u8 e7[3] = {0, 0, 0};
    yvak::u8 ec[3] = {0, 0, 0};
    yvak::u8 raw[6] = {0, 0, 0, 0, 0, 0};
    yvak::u8 fingers = 0;
    yvak::i32 tx = 0, ty = 0;
    volatile yvak::u32 packets = 0, wheelEvents = 0, usbEvents = 0, syncErr = 0;
    volatile int edgeMaxX = 0, edgeFrom = 0;   // Synaptics: дальний x пальца и начало полосы прокрутки
};
Info info();

struct Prefs {
    int speed = 3;
    int scroll = 1;
    bool invert = false;
    bool middleScroll = true;
    bool tap = true;
    bool edge = true;
    bool native = true;
    int tpSpeed = 3;      // скорость указателя под пальцем, 1..5
    int tpScroll = 3;     // скорость прокрутки двумя пальцами, 1..5
    bool tpNatural = false;  // прокрутка как на телефоне
    bool tpDrag = true;   // касание, а следом палец - тянем окно
};
Prefs& prefs();
}
