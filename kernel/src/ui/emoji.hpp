// ЫвакОС - цветные эмодзи. Живут в текстовом слое, поэтому работают везде: в чате,
// в браузере, в заметках. Картинки лежат в образе и распаковываются по мере надобности.
#pragma once
#include "core.hpp"

namespace yvak::ui {
class Painter;

// Сколько байт занимает эмодзи в начале строки: последовательность с ZWJ, флаг,
// оттенком кожи считается за один знак. 0 - тут обычная буква.
// index < 0 значит невидимый хвост вроде FE0F: места не занимает и не рисуется.
int emojiMatch(const char* s, int len, int& index);

// Ширина в единицах 1/64, как у advance64.
int emojiAdvance64(int fontSize);
void emojiDraw(Painter& p, int index, Rect dst);
}
