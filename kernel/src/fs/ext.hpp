// ЫвакОС - узел файла на подключённом томе: где он лежит. Только для кода ФС.
#pragma once
#include "ramfs.hpp"
#include "vol.hpp"

namespace yvak::fs {
struct Ext {
    vol::Volume* v;
    yvak::u64 loc;
    yvak::u64 size;
    vol::Cursor cur;
    bool listed;
    yvak::u32 slot;
};

vol::Dir dirOf(Node* d);
void keepDir(Node* d, const vol::Dir& r);
}
