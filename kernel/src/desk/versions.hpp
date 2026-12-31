// ЫвакОС - прежние версии файлов (versions.cpp).
//
// Перед тем как файл из домашней папки перезапишут, его старое содержимое откладывается в
// ~/.версии. Делает это сама ФС (fs::setKeeper), поэтому работает для любой программы.
#pragma once
#include "desk.hpp"

namespace yvak::desk::versions {
struct Item { u32 stamp; u64 size; };         // время, когда это содержимое записали
void tick();                                  // из цикла интерфейса: вход, выход, настройка
int  list(const char* path, Item* out, int max);              // от новых к старым
// Содержимое версии, освобождать freeBytes.
char* read(const char* path, u32 stamp, u64& n);
bool  drop(const char* path, u32 stamp);
// Забыть файл или папку со всем внутри. wipe - затереть на диске (папку убрали под пароль).
void  forget(const char* path, bool wipe = false);
void  usage(u64& bytes, u32& files, u32& count);
void  clearAll();
// Есть ли смысл показывать пункт меню: файл лежит там, где версии хранятся.
bool  covers(const char* path);
Window* launchVersions(const char* path);
}
