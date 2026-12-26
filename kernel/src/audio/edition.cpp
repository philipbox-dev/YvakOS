// ЫвакОС - синтез звуков Aurora и Zen. Отдельным файлом: считает на SSE, а остальной
// звук собирается без плавающей точки (см. AI_SRCS в Makefile).
#include "edition.hpp"

namespace yvak::audio::edition {
void synthesize(const Score& s, bool zen, float* acc, i16* out) { render(s, zen, acc, out); }
}
