// ЫвакОС - лёгкая замена std::function для обработчиков кнопок и меню.

#pragma once
#include "../types.h"
#include "../lib/string.h"
#include "../lib/new.hpp"

namespace yvak::ui {
template <typename Sig> class Fn;

template <typename R, typename... A>
class Fn<R(A...)> {
public:
    Fn() = default;
    Fn(decltype(nullptr)) {}
    template <typename F>
    Fn(F f) {
        static_assert(sizeof(F) <= sizeof(buf_), "слишком большой захват в лямбде");
        static_assert(__is_trivially_copyable(F), "захват лямбды должен быть простым (указатели, числа)");
        new (buf_) F(f);
        call_ = [](const void* p, A... a) -> R { return (*(F*)p)(a...); };
    }
    explicit operator bool() const { return call_ != nullptr; }
    R operator()(A... a) const {
        if (!call_) return R();
        return call_(buf_, a...);
    }

private:
    alignas(16) unsigned char buf_[48] = {};
    R (*call_)(const void*, A...) = nullptr;
};
}
