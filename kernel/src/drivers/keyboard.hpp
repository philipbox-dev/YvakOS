// ЫвакОС - драйвер клавиатуры PS/2 (scancode set 1), раскладки US + RU.
#pragma once
#include "../types.h"

namespace yvak::keyboard {

// Спецклавиши и сочетания - коды в Private Use Area (>= 0xE000), которые обычные
// потребители текста игнорируют (вставляют только cp в [' '..0xE000)), а
// редакторы обрабатывают явно (перемещение курсора, Ctrl-хоткеи).
constexpr yvak::u32 KEY_SPECIAL = 0xE000;
constexpr yvak::u32 KEY_LEFT   = 0xE000;
constexpr yvak::u32 KEY_RIGHT  = 0xE001;
constexpr yvak::u32 KEY_UP     = 0xE002;
constexpr yvak::u32 KEY_DOWN   = 0xE003;
constexpr yvak::u32 KEY_HOME   = 0xE004;
constexpr yvak::u32 KEY_END    = 0xE005;
constexpr yvak::u32 KEY_DELETE = 0xE006;
constexpr yvak::u32 KEY_PGUP   = 0xE007;
constexpr yvak::u32 KEY_PGDN   = 0xE008;
constexpr yvak::u32 KEY_CTRL_C = 0xE010;
constexpr yvak::u32 KEY_CTRL_X = 0xE011;
constexpr yvak::u32 KEY_CTRL_V = 0xE012;
constexpr yvak::u32 KEY_CTRL_Z = 0xE013;
constexpr yvak::u32 KEY_CTRL_Y = 0xE014;
constexpr yvak::u32 KEY_CTRL_S = 0xE015;
constexpr yvak::u32 KEY_CTRL_A = 0xE016;
constexpr yvak::u32 KEY_CTRL_N = 0xE017;   // новая папка (Файлы)
constexpr yvak::u32 KEY_CTRL_R = 0xE018;   // переименовать (Файлы)
constexpr yvak::u32 KEY_MENU   = 0xE017;   // Ctrl+E - открыть/закрыть меню "Пуск"

enum class Layout { US, RU };

void init();                              // регистрирует обработчик IRQ1
bool poll(yvak::u32& codepoint);          // достать символ из очереди (UTF-8 codepoint)
Layout layout();                          // текущая раскладка
void setLayout(Layout l);                 // задать раскладку
bool consumeLayoutChange();               // true один раз после смены раскладки
void usbReport(const yvak::u8* report);   // 8-байтный boot-отчёт USB-клавиатуры

} // namespace yvak::keyboard
