// ЫвакОС - глобальные сочетания клавиш: таблица действий с сочетаниями по умолчанию и
// разбор строк вида "Ctrl+Alt+T". Свои сочетания лежат в настройках keys.<действие>
// списком через точку с запятой ("-" значит без сочетания). Здесь нет ничего от ядра,
// поэтому всё проверяется на хосте (tests/test_hotkeys.cpp); выполняет действия main.cpp.

#pragma once
#include "../types.h"
#include "../drivers/keyboard.hpp"

namespace yvak::desk::hotkeys {
constexpr int MAX_PER_ACTION = 3;

struct Combo { u8 mods = 0; u16 key = 0; };
struct Action { const char* id; const char* name; const char* defaults; };

bool parse(const char* s, Combo& out);
void format(const Combo& c, char* out, int cap);
bool matches(const Combo& c, u16 key, u8 mods);

// Список "A; B": число разобранных (до MAX_PER_ACTION), -1 если что-то не разобралось.
int  parseList(const char* s, Combo* out);
void formatList(const Combo* c, int n, char* out, int cap);

int actionCount();
const Action& actionAt(int i);
int findAction(const char* id);
}
