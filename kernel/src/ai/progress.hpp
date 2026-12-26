// ЫвакОС - отчёт о ходе долгой операции.

#pragma once

namespace yvak::ai {
using Progress = void (*)(int percent, const char* phase);
}
