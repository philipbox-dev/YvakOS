// ЫвакОС - приложения на JavaScript (пакеты .yapp).
#pragma once
#include "../ui/wm.hpp"

namespace yvak::js {

using AppOut = void (*)(const char*);

// Папка Имя.yapp (app.ini + main.js) или отдельный .js файл.
ui::Window* runApp(const char* path, AppOut out = nullptr);
// trusted даёт скрипту объект desk: он меняет тему, панель, клавиши всей системы.
ui::Window* runSource(const char* src, const char* name, const char* dir, const char* icon, AppOut out = nullptr, bool trusted = false);
// Запуск из ЫвакIDE: текст из редактора, права и версия API из app.ini в папке dir.
// Человек запускает свой код, поэтому окна согласия нет.
ui::Window* runFromEditor(const char* src, const char* name, const char* dir, const char* icon, AppOut out = nullptr);
// Скрипты из ~/Автозапуск после входа. Им своё окно не положено.
void runAutostart();
// Запись в автозапуск дала бы любому скрипту доступ к desk при следующем входе.
bool inAutostart(const char* fullPath);
bool wantsDesk(const char* iniText);
// Глобальные клавиши из desk.hotkey, true если клавишу забрал скрипт.
bool deskHotkey(const ui::KeyEvent& e);

// Копирует папку .yapp в ~/Приложения.
bool installApp(const char* path, char* nameOut = nullptr, int cap = 0);

struct InstalledApp { char path[200]; char name[96]; char icon[32]; };
int installedApps(InstalledApp* out, int cap);
bool isAppPath(const char* name);
bool checkSource(const char* src, AppOut out);

} // namespace yvak::js
