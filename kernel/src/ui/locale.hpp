#pragma once
namespace yvak::ui::locale {
inline bool english = false;
// Локализую только неизменяемые подписи системы. Текст файлов, сообщения
// пользователей, имена и фрагменты с заданной длиной оставляю как есть.
const char* lookup(const char* label);
bool isPart(const char* piece);
#ifdef YVAK_KERNEL
extern "C" const char __rodata_start[], __rodata_end[];
inline const char* tr(const char* label) {
    auto addr = reinterpret_cast<unsigned long long>(label);
    if (!english || addr < reinterpret_cast<unsigned long long>(__rodata_start) ||
        addr >= reinterpret_cast<unsigned long long>(__rodata_end)) return label;
    return lookup(label);
}
// Кусок составной подписи (" МиБ", ", свободно ", "Осталось: "): перевод с теми же краями.
// Голые слова не трогаю: из них собирают и пути ("Загрузки"), а папка от языка не меняется.
inline const char* part(const char* piece) {
    auto addr = reinterpret_cast<unsigned long long>(piece);
    if (!english || !piece || addr < reinterpret_cast<unsigned long long>(__rodata_start) ||
        addr >= reinterpret_cast<unsigned long long>(__rodata_end) || !isPart(piece)) return piece;
    return lookup(piece);
}
#else
inline const char* tr(const char* label) { return label; }
inline const char* part(const char* piece) { return piece; }
#endif
}
