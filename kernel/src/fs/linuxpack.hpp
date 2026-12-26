// ЫвакОС - слой Linux: общий корень /linux/debian и программы /linux/apps/<id>.
//
// Корень - сжатый образ root.ylx. Он приходит с системой на разделе EFI или ставится
// из окна "Программы Linux" в /home/linux. Программа - такой же образ, но только с тем,
// чего в корне нет: lx/path.cpp накладывает его поверх корня, ничего не распаковывая.
#pragma once
#include "ramfs.hpp"

namespace yvak::linuxpack {
constexpr int MAX_LAYERS = 31;
extern const char* const ROOT_FILE;     // /home/linux/root.ylx
extern const char* const APPS_DIR;      // /home/linux/apps

// Подключить корень и программы. Повторный вызов ничего не делает. false - корня нет.
bool mountAll();
// После установки: подключить поставленное сейчас.
bool mountRoot();
bool mountLayer(const char* id);
// Отключить перед удалением файла. Программы Linux к этому времени должны закончиться.
void unmountRoot();
void unmountLayer(const char* id);

bool rootMounted();
bool rootBuiltIn();                     // корень с раздела EFI: пришёл с системой
fs::Node* layerRoot(int i);
const char* layerId(int i);             // "" - место свободно
yvak::u32 layerMask(const char* path);  // "/linux/apps/gimp" или "/linux/apps" - все
}
