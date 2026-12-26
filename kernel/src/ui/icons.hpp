// ЫвакОС - набор картинок интерфейса (YKI2): плитки приложений, контурные

#pragma once
#include "core.hpp"

namespace yvak::ui {
struct Image {
    const u8* data;
    int w, h;
    int kind;
    int hotX, hotY;
};

namespace icons {
bool init();

const Image* find(const char* name, int size);
// Подменяет плитки приложений набором Breeze, где он есть.
void setBreeze(bool on);
// Фильтр плиток приложений (iconfilter::Kind): монохром от dark к light, серые, круглые.
void setFilter(int kind, u32 dark, u32 light);
bool has(const char* name);
// Своя картинка под именем name (значок программы Linux). Повторно под тем же именем не меняет.
bool addPicture(const char* name, const u8* data, u64 size);
}
}
