// ЫвакОС - вход записи HDA: какой микрофон взять, сколько усилить, из какого канала читать.
// Чистый код без железа, проверяет tests/test_hdainput.cpp.
#pragma once
#include "../types.h"

namespace yvak::hda::input {
enum Kind : int { NONE = 0, JACK = 1, BUILTIN = 2, LINE = 3 };

struct Source { int kind = NONE; bool sense = false, present = false; };   // sense - гнездо чувствует штекер

// Занятое гнездо лучше встроенного микрофона, пустое не берём. Гнездо без датчика идёт после
// встроенного: иначе на ноутбуке писалась бы тишина с пустого гнезда.
inline int rank(const Source& s) {
    if (s.kind == JACK) return s.sense && s.present ? 0 : s.sense ? 4 : 2;
    if (s.kind == BUILTIN) return 1;
    if (s.kind == LINE) return s.sense && s.present ? 3 : 5;
    return 99;
}
inline int choose(const Source* s, int n) {
    int best = -1;
    for (int i = 0; i < n; ++i) if (s[i].kind != NONE && (best < 0 || rank(s[i]) < rank(s[best]))) best = i;
    return best;
}

// Шаг усилителя: ноль децибел плюс добавка, quarters - четверти децибела. Что вошло, вычитается:
// остаток достанется следующему усилителю на пути.
inline u32 gainStep(u32 caps, int& quarters) {
    const u32 steps = (caps >> 8) & 0x7F, size = ((caps >> 16) & 0x7F) + 1;
    u32 at = caps & 0x7F;
    if (at > steps) at = steps;
    u32 more = quarters > 0 ? (u32)quarters / size : 0;
    if (more > steps - at) more = steps - at;
    quarters -= (int)(more * size);
    return at + more;
}

// Стерео в моно. Пополам нельзя: у части ноутбуков второй канал цифрового микрофона перевёрнут,
// и сумма даёт тишину, у других он пуст. Берём громкий, меняем его только при большой разнице.
class Mono {
public:
    void run(const yvak::i16* st, u32 frames, yvak::i16* out) {
        u64 l = 0, r = 0;
        for (u32 i = 0; i < frames; ++i) { l += mag(st[i * 2]); r += mag(st[i * 2 + 1]); }
        if (frames) { left_ = (left_ * 7 + l / frames) / 8; right_ = (right_ * 7 + r / frames) / 8; }
        const u64 mine = side_ ? right_ : left_, other = side_ ? left_ : right_;
        if (other > mine * 3 + 8) side_ ^= 1;
        for (u32 i = 0; i < frames; ++i) out[i] = st[i * 2 + side_];
    }
private:
    static u32 mag(int v) { return (u32)(v < 0 ? -v : v); }
    u64 left_ = 0, right_ = 0;
    int side_ = 0;
};
}
