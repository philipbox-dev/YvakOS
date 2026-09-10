// ЫвакОС - куча ядра: kmalloc / kfree.
#pragma once
#include "../types.h"

namespace yvak::heap {

void init();
void* kmalloc(yvak::u64 size);
void  kfree(void* ptr);

yvak::u64 totalBytes();
yvak::u64 usedBytes();

} // namespace yvak::heap
