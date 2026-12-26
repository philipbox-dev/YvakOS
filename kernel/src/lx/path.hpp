// ЫвакОС - пути программ Linux (path.cpp).
#pragma once
#include "internal.hpp"

namespace yvak::lx {
constexpr int AT_FDCWD = -100;
constexpr char LINK_MAGIC[] = "!<symlink>";
constexpr int LINK_MAGIC_LEN = 10;

// base + rel с разбором ".", ".." и лишних "/". Результат всегда абсолютный.
bool joinPath(const char* base, const char* rel, char* out, int cap);
// Путь Linux -> путь в нашей ФС (с корнем процесса), ссылки не разворачивает.
void ourPath(Proc* p, const char* lp, char* out, int cap);
// Цель ссылки (длина) или -1, если узел - не ссылка.
int  linkTarget(void* node, char* out, int cap);
// Папка, где создавать lp, и имя в ней. nullptr - папки нет.
void* parentOf(Proc* p, const char* lp, const char*& name);
}
