// ЫвакОС - внутреннее для клиента Telegram.
#pragma once
#include "tl.hpp"

namespace yvak::tg {
void srpRemember(const Obj* password);
bool srpAnswer(const char* pass, Out& out);
}
