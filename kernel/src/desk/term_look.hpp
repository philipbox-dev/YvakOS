// ЫвакОС - цветовые схемы Терминала и вид курсора.
#pragma once
#include "desk.hpp"

namespace yvak::desk {
struct TermLook {
    const char* name;
    u32 bg, fg, dim, error, ok, warn, info, bold, red, blue;
    u32 accent;         // приглашение и курсор; 0 - акцент темы
};
enum TermCursor { TCUR_BLOCK, TCUR_BAR, TCUR_LINE, TCUR_COUNT };

int termLookCount();
const TermLook& termLook(int i);
// Выбранная схема. Пока человек не выбрал сам, её подсказывает оболочка.
int termLookCurrent();
}
