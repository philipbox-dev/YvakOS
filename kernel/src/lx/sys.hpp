// ЫвакОС - вызовы Linux про память, время и сведения о системе (sys.cpp).
#pragma once
#include "internal.hpp"

namespace yvak::lx {
bool miscSyscall(Proc* p, Task* t, u64 nr, const u64* a, i64& ret);
// Какая библиотека отображена по адресу: "путь+смещение". false - не знаем.
bool whereIs(int pid, u64 addr, char* out, int cap);
void profileHit(int pid, u64 rip, bool user, u32 nr);
void profileDump();
void stackTrace(Proc* p, u64 rsp, const char* why);   // грубо: адреса на стеке, что попали в библиотеки
}
