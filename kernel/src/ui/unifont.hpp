// ЫвакОС - запасной шрифт GNU Unifont: всё, чего нет в Inter и JetBrains Mono.
#pragma once
#include "text.hpp"

namespace yvak::ui::unifont {
// Глиф кода cp под кегль size: сглаженная маска, как у основных шрифтов. Маска живёт
// в кэше до следующих нескольких сотен вызовов, рисовать её надо сразу.
bool glyph(int size, u32 cp, Glyph& out);
// Ширина в 1/64 точки без построения маски.
bool advance64(int size, u32 cp, int& adv);
bool has(u32 cp);

// Для тестов на хосте: подсунуть файл вместо вшитого в ядро.
void setData(const u8* data, u64 size);
}
