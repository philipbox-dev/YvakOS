// ЫвакОС - сокеты программ Linux (sock.cpp).
#pragma once
#include "internal.hpp"

namespace yvak::lx {
Fd*  sockNew(int family, int type, int flags);
void sockClose(Fd* f);
u32  sockSeq(Fd* f);                 // счётчик поступлений: EPOLLET срабатывает на каждое новое
}
