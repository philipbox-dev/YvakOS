// ЫвакОС - окно "Сетевые папки" и те папки, что подключаются сами при входе.
#pragma once
#include "desk.hpp"

namespace yvak::desk {
Window* launchNetwork(const char* arg);        // arg - адрес вида \\компьютер\папка или пусто
void networkTick();                            // из цикла стола: подключить запомненное
void networkLogout();                          // выход пользователя: чужих папок новому не оставлять
}
