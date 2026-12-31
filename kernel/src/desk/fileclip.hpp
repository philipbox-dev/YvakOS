// ЫвакОС - буфер файлов, общий для Файлов и рабочего стола: что вырезано или
// скопировано, вставка в папку и окно "Свойства". Раньше это жило внутри Файлов, и
// рабочий стол не мог ни скопировать значок, ни вставить его в другую папку.

#pragma once
#include "desk.hpp"

namespace yvak::desk {
// Кладёт узел в буфер. cut: при вставке файл переедет, а не скопируется.
void clipFiles(fs::Node* n, bool cut);
// То же для пачки файлов.
void clipFiles(fs::Node* const* list, int n, bool cut);
int clipCount();
bool clipHas(const fs::Node* n);
// Первое, что лежит в буфере (nullptr, если ничего или узел уже удалён).
fs::Node* clipNode();
bool clipIsCut();
// Вставляет буфер в dir. Возвращает то, что появилось в dir, или nullptr.
fs::Node* clipPaste(Window* owner, fs::Node* dir);
// Путь узла в системный буфер обмена и уведомление.
void copyPathOf(fs::Node* n);
// Переименовать пачкой (rename_many.cpp): все файлы из одной папки.
void renameMany(Window* owner, fs::Node* const* files, int n, Fn<void()> after);
// Окно со сведениями: путь, тип, размер, даты, права.
void showProperties(Window* owner, fs::Node* f);
}
