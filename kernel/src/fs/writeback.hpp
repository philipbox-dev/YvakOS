// ЫвакОС - отложенная запись файлов на томах для программ Linux.
#pragma once
#include "ramfs.hpp"

namespace yvak::fs {
// Записать кусок с любого места. Файл на томе меняется в памяти (все чтения сразу видят
// новое), а на диск уходит чуть позже одним куском.
bool writeAt(Node* f, yvak::u64 off, const char* data, yvak::u64 len);
bool resize(Node* f, yvak::u64 size);
// Весь файл отложенной записью: вызвавший не ждёт диск.
bool writeLater(const char* path, const char* data, yvak::u64 len);
bool writeLater(Node* f, const char* data, yvak::u64 len);
bool flushFile(Node* f);          // fsync: дождаться диска
void flushSoon(Node* f);          // файл закрыли: на диск в ближайшие доли секунды
void flushWrites();               // всё отложенное сейчас (выключение, извлечение диска)
void forgetWrites(Node* f);       // узла больше нет или его переписали целиком
void startWriteback();
}
