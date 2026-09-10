// ЫвакОС - простая файловая система в оперативной памяти (дерево узлов на куче).
#pragma once
#include "../types.h"

namespace yvak::fs {

constexpr int NAME_MAX = 63;

struct Node {
    char  name[NAME_MAX + 1];
    bool  isDir;
    Node* parent;
    Node* firstChild;   // для каталога
    Node* nextSibling;
    char* data;         // для файла
    yvak::u64 size;
    yvak::u64 cap;
};

void  init();
Node* root();

Node* find(Node* dir, const char* name);           // прямой потомок по имени
Node* resolve(const char* path, Node* cwd);        // разбор пути (абсолютного/относительного)
Node* mkdir(Node* dir, const char* name);
Node* createFile(Node* dir, const char* name);
bool  write(Node* file, const char* data, yvak::u64 len, bool append);
bool  remove(Node* node);

// Собрать абсолютный путь узла в buf (например, для приглашения шелла).
void  pathOf(Node* node, char* buf, yvak::u64 bufSize);

// Постоянное хранилище (раздел YVAK на блочном устройстве).
bool  diskPresent();
bool  saveToDisk();      // сериализовать дерево в примонтированный раздел
bool  loadFromDisk();    // прочитать раздел и заменить текущее дерево

// Смонтировать/отформатировать собственный раздел (границы в LBA, включительно).
bool  mount(yvak::u64 firstLba, yvak::u64 lastLba);  // загрузить ФС; false - раздел "сырой"
bool  format(yvak::u64 firstLba, yvak::u64 lastLba); // разметить и записать текущее дерево
bool  sync();            // сохранить в примонтированный раздел
bool  mounted();

} // namespace yvak::fs
