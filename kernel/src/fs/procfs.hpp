// ЫвакОС - /proc и /dev: файлы, содержимое которых собирается при обращении.
#pragma once
#include "ramfs.hpp"

namespace yvak::procfs {
void lookup(fs::Node* dir, const char* name);
void refresh(fs::Node* dir);
bool write(fs::Node* f, const char* data, yvak::u64 len);
void devName(int dev, int part, char* out);
}
