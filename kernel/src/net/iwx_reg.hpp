// ЫвакОС - регистры и команды Intel Wi-Fi 6 из OpenBSD iwx(4) без изменений, с тем,
// чего файлу не хватает от ядра OpenBSD.
#pragma once
#include "../types.h"
#include "../lib/string.h"
namespace yvak::net::iwx {
namespace reg {
using int8_t = i8; using int16_t = i16; using int32_t = i32;
using uint8_t = u8; using uint16_t = u16; using uint32_t = u32; using uint64_t = u64;
inline constexpr uint32_t le32toh(uint32_t v) { return v; }
inline uint32_t le32_to_cpup(const uint32_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
struct ieee80211_frame { uint8_t bytes[24]; };
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-const-variable"
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wc++11-narrowing"
#pragma clang diagnostic ignored "-Wc99-designator"
#define __packed __attribute__((packed))
#define ETHER_ADDR_LEN 6
#define IEEE80211_NWID_LEN 32
#include "../../third_party/iwx/if_iwxreg.h"
#undef __packed
#pragma clang diagnostic pop
}
}
