// ЫвакОС - размещающий new (в freestanding-сборке заголовка <new> нет).
#pragma once
#include "../types.h"
#if __has_include(<new>) && !defined(YVAK_KERNEL)
#include <new>
#else
inline void* operator new(yvak::usize, void* p) noexcept { return p; }
#endif
