#pragma once
#include "../types.h"
namespace yvak::net::ccmp {
// 3-address data MPDUs, with optional QoS. Caller enforces per-key/TID replay counters.
int seal(const u8 key[16], u64 pn, int keyId, u8* frame, int length, int capacity);
int open(const u8 key[16], u8* frame, int length, u64& pn);
}
