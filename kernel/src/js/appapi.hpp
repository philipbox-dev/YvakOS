// ЫвакОС - API приложений версии 2 (этапы П0-П5): права, двоичные файлы, картинки,
// диалоги и меню, сеть (fetch и TCP), шифрование, буфер обмена, звук, сведения о системе.
// Живёт рядом с app.cpp: тот даёт окно, холсты и вызов JS, здесь всё новое.
#pragma once
#include "quickjs.h"
#include "../ui/core.hpp"

namespace yvak::ui { class Window; }

namespace yvak::js {
// Права из строки permissions= в app.ini.
enum Perm : u32 {
    PERM_DESK = 1,         // оформление, панель, клавиши, раскладка окон
    PERM_NET = 2,          // fetch и TCP
    PERM_FILES = 4,        // файлы вне своей папки (без него только своя папка и выбранное в диалоге)
    PERM_CLIPBOARD = 8,    // чтение и запись буфера обмена
    PERM_MIC = 16,         // запись звука (появится вместе с записью в системе)
    PERM_SYSTEM = 32,      // сведения о системе и потоках
};
constexpr int PERM_COUNT = 6;
const char* permId(int i);       // "desk", "net", ...
const char* permTitle(int i);    // "Оформление системы", ...
u32 parsePermissions(const char* list);

// Что app.cpp даёт этому модулю.
struct AppHooks {
    void (*fullPath)(void* app, const char* p, char* full, int cap);
    bool (*mayWrite)(void* app, const char* full);
    ui::Surface* (*canvas)(void* app, int h);     // поверхность холста или nullptr
    void (*canvasDirty)(void* app, int h);
    ui::Window* (*window)(void* app);
    void (*call)(void* app, const char* fn, int argc, JSValue* argv);  // __app[fn](...)
    const char* (*dir)(void* app);
    JSContext* (*context)(void* app);
};

// api: 1 - старые приложения (всё как было), 2 - новые с правами.
void installApi2(JSContext* ctx, JSValue apiObj, void* app, u32 perms, int apiVersion, const AppHooks& hooks);
extern const char* const PRELUDE2;
// Можно ли приложению читать этот путь. У api=1 всё как было, у api=2 без права files
// только своя папка и выбранное человеком в диалоге.
bool api2MayRead(void* app, const char* full);
bool api2MayWrite(void* app, const char* full);
void api2Tick(void* app);        // раз в такт окна: ответы сети, сокеты, звук
void api2Forget(void* app);      // приложение закрылось: всё его отпустить
}
