// ЫвакОС - vDSO для программ Linux (vdso.cpp).
#pragma once
#include "internal.hpp"

namespace yvak::lx {
u64  mapVdso(Proc* p);       // отобразить процессу; адрес образа для AT_SYSINFO_EHDR, 0 - не вышло
void vdsoTick();             // первое ядро, каждый тик: время в страницу VVAR
}
