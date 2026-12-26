// ЫвакОС - блок с плавающей точкой и SSE.

#pragma once
#include "../types.h"

namespace yvak::fpu {
// Место под состояние потока: XSAVE с x87, SSE и AVX занимает до ~1 КБ, берём с запасом.
constexpr yvak::u64 STATE_SIZE = 4096;
constexpr yvak::u64 STATE_ALIGN = 64;

void init();
void initCpu();
bool available();
bool avx();                    // AVX включён (XCR0), программы могут им пользоваться
// Для кадров сигналов Linux: XSAVE есть и включён, какие части (XCR0) и сколько байт.
bool usesXsave();
yvak::u64 xsaveMask();
yvak::u32 xsaveSize();

void initState(void* area);
void save(void* area);
void restore(const void* area);
}
