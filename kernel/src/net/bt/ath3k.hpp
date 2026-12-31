// ЫвакОС - Bluetooth: адаптеры Atheros AR3012 (в паре с Wi-Fi AR9462 и AR9565). После питания в них
// живёт только ПЗУ. Прошивка уходит до протокола, потом адаптер отключается и приходит уже готовым.
#pragma once
#include "loader.hpp"

namespace yvak::net::bt::ath3k {
struct Usb {
    void* ctx = nullptr;
    int  (*control)(void*, u8 type, u8 req, void* data, int n) = nullptr;   // сколько байт прошло, < 0 - отказ
    bool (*bulk)(void*, const u8* p, int n) = nullptr;                      // точка 2
};
enum class Result : u8 { READY, AGAIN, FAILED };                            // AGAIN - сейчас переподключится
bool mine(u16 vid, u16 pid);
Result prepare(const Usb& usb, u16 rev, void (*log)(const char*), Blob (*find)(const char*) = firmware);
}
