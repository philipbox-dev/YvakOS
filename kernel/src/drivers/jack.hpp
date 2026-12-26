// ЫвакОС - решение по датчику штекера. На Dell M6400 датчик дребезжит: "вставлены" и
// "вынуты" сменяли друг друга дважды в секунду, динамик щёлкал, а журнал забивался.
// Верим только состоянию, которое продержалось, а гнезду, что меняется без конца, не верим
// совсем. Без железа: проверяется в tests/test_jack.cpp.
#pragma once
#include "../types.h"

namespace yvak::hda {
class JackFilter {
public:
    static constexpr int HOLD = 5;                       // опросов подряд, при 300 мс это 1,5 с
    static constexpr int FLAPS = 12, WINDOW = 100;       // столько смен за 30 с - датчик врёт

    // Новый отсчёт. true - решение поменялось, смотреть plugged() и broken().
    bool sample(bool in) {
        if (broken_) return false;
        if (raw_ >= 0 && (raw_ == 1) != in) ++flaps_;
        if (++tick_ >= WINDOW) tick_ = flaps_ = 0;
        if (flaps_ >= FLAPS) { broken_ = true; return true; }
        same_ = raw_ == (int)in ? same_ + 1 : 1;
        raw_ = in;
        // Самый первый отсчёт берём сразу, иначе полторы секунды играют оба выхода.
        if (state_ >= 0 && same_ < HOLD) return false;
        if (state_ == raw_) return false;
        state_ = raw_;
        return true;
    }
    bool plugged() const { return state_ == 1 && !broken_; }
    bool broken() const { return broken_; }

private:
    int raw_ = -1, state_ = -1, same_ = 0, flaps_ = 0, tick_ = 0;
    bool broken_ = false;
};
}
