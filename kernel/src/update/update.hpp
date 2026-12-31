// ЫвакОС - обновление системы на месте: с сайта или из файла ISO, с возвратом на прошлую
// версию. Работает свой поток, окно (desk/app_update.cpp) и команда update только смотрят.
#pragma once
#include "../types.h"

namespace yvak::update {
enum Phase : u8 { P_IDLE, P_CHECKING, P_LATEST, P_FOUND, P_WORKING, P_READY, P_FAILED };

struct Status {
    Phase phase = P_IDLE;
    char version[16] = {}, news[256] = {};   // что нашли
    char edition[16] = {};
    u64 build = 0, need = 0;                 // need - сколько качать
    bool fromFile = false, otherEdition = false;
    bool trusted = false;                    // подписано Ывак Inc.
    const char* stage = "";
    u64 done = 0, total = 0;
    char error[160] = {};
};

// Строка загрузчика: где лежат список файлов и оглавление обоев этой версии.
void init(const char* cmdline);
const char* idxPath();
// После входа: отметить удачную загрузку, раз в сутки спрашивать сайт.
void start();

const char* refuse();              // почему обновить нельзя, nullptr - можно
void check();                      // спросить сайт
void checkFile(const char* iso);   // посмотреть, что в файле
void install();                    // поставить найденное
void cancel();
bool rollback();                   // прошлая версия станет первой, дальше перезагрузка
bool canRollback();
bool isImage(const char* path);    // образ ЫвакОС, из которого можно обновиться
Status status();
u64 currentBuild();                // 0 - неизвестна
bool automatic();
void setAutomatic(bool on);
}
