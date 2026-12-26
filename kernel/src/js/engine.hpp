// ЫвакОС - JavaScript (QuickJS).
#pragma once

namespace yvak::js {

// Выполнить код и вернуть результат строкой (для команды js в терминале).
bool evalToString(const char* src, char* out, int cap);

} // namespace yvak::js
