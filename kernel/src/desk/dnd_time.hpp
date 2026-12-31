// ЫвакОС - попадает ли минута суток в тихие часы. Проверяет tests/test_dnd.cpp.
#pragma once
namespace yvak::desk::dnd {
// from и to - часы. "С 22 до 8" идёт через полночь, одинаковые часы - круглые сутки.
inline bool quietAt(int minute, int from, int to) {
    int a = from * 60, b = to * 60;
    if (a == b) return true;
    return a < b ? minute >= a && minute < b : minute >= a || minute < b;
}
}
