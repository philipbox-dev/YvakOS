// ЫвакОС - память для lib/backup.hpp из кучи ядра.
#pragma once
#include "../lib/backup.hpp"
#include "../mem/heap.hpp"

namespace yvak::backup {
inline void* grab(u64 n) { return heap::kmalloc(n ? n : 1); }
inline void drop(void* p) { heap::kfree(p); }
}
