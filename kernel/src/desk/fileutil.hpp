// ЫвакОС - общее для приложений, работающих с файлами: значки, типы, размеры,

#pragma once
#include "desk.hpp"

namespace yvak::desk {
const char* fileIcon(fs::Node* n);
// Цветной значок файла или папки (tools/fileart.py), размеры от 16 до 128.
const char* fileArt(fs::Node* n);
const char* trashArt();                // корзина пустая или полная
Color fileTint(fs::Node* n);
const char* fileType(fs::Node* n);
void sizeText(u64 bytes, char* out);
void dateText(u32 stamp, char* out, bool withTime = true);
bool hasExt(const char* name, const char* ext);
bool isImage(fs::Node* n);
bool isVideo(fs::Node* n);
bool isAudio(fs::Node* n);
bool isTextFile(fs::Node* n);

fs::Node* homeDir();
fs::Node* userDir(const char* name);
fs::Node* trashDir();

fs::Node* appDataDir(const char* app);

char* readAll(fs::Node* f, int* lenOut);
bool  writeAll(fs::Node* dir, const char* name, const char* data, int len);

// В Корзину (fileundo.cpp), запоминая прежнее место. false - не вышло, файл на месте.
bool moveToTrash(fs::Node* n);

// Заполненность диска для того, что рисуется каждый кадр (виджеты, строка Файлов): прошлое
// значение, обновляется не чаще раза в 2 с и только если замок ФС свободен. fs::stats
// обходит всё дерево под замком, а пока программа пишет на флешку, ждал бы весь стол.
const fs::Stats& diskStats();

enum FileDlgMode { FD_OPEN, FD_SAVE, FD_FOLDER };
void fileDialog(Window* owner, int mode, const char* title, const char* startDir,
                const char* defaultName, Fn<void(const char*)> onPick);
}
