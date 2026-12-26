// ЫвакОС - /proc для программ Linux (procfs.cpp).
#pragma once
#include "internal.hpp"

namespace yvak::lx {
enum ProcNode : u8 { PN_NONE, PN_FILE, PN_DIR };
// Что лежит по пути /proc/...; память процесса и cpuinfo отдаёт files.cpp.
ProcNode procNode(const char* lp);
// Содержимое файла или папки (куча ядра, освобождает вызвавший). У папки это записи
// подряд: байт вида (DT_*) и имя с нулём в конце.
char* procText(const char* lp, u64& len);
}
