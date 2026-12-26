// ЫвакОС - экран критической ошибки (см. panicscreen.cpp).
#pragma once
#include "../types.h"

namespace yvak::ui::panicscreen {
struct Info {
    const char* reason;
    const char* thread;
    u64 rip, address, errorCode;
    bool hasAddress;
    const char* log;
};
// Вернёт false, если рисовать нечем: тогда вызывающий выводит простой текст.
bool paint(const Info& info);
}
