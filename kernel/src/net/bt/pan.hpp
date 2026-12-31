// ЫвакОС - Bluetooth: интернет телефона как обычная сетевая карта.
#pragma once
#include "profiles.hpp"

namespace yvak::net::bt::pan {
void tick(Host& h, Profiles& p);             // поток Bluetooth: поднять карту, передать накопленное
void frame(const u8* f, int n);              // кадр из телефона
void down();
bool up();
}
