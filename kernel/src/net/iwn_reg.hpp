// ЫвакОС - регистры и команды Intel WiFi Link 5000 из OpenBSD iwn(4) без изменений, с тем,
// чего файлу не хватает от ядра OpenBSD.
#pragma once
#include "../types.h"
#include "../lib/string.h"
namespace yvak::net::iwn {
namespace reg {
using int8_t = i8; using int16_t = i16; using int32_t = i32;
using uint8_t = u8; using uint16_t = u16; using uint32_t = u32; using uint64_t = u64;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-const-variable"
#pragma clang diagnostic ignored "-Wc++11-narrowing"
#define __packed __attribute__((packed))
#define IEEE80211_ADDR_LEN 6
#define IEEE80211_TKIP_MICLEN 8
#define IEEE80211_NWID_LEN 32
#define EDCA_NUM_AC 4
#define IWN_MAX_CHAN_PER_BAND 14
// В C эта структура видна снаружи той, где описана, в C++ нет.
struct iwn5000_wimax_event { uint8_t request, window, reserved, flags; };
#include "../../third_party/iwn/if_iwnreg.h"
#undef __packed
#pragma clang diagnostic pop
}
}
