// ЫвакОС - резервные копии домашней папки на другой диск (backups.cpp, окно в app_backup.cpp).
//
// Хранилище лежит на диске в "ЫвакОС-копии/<имя>-<номер>", формат в lib/backup.hpp. Диск узнаём
// по номеру хранилища, а не по букве или имени, поэтому его можно втыкать в любой порт.
#pragma once
#include "desk.hpp"

namespace yvak::desk::backups {
enum Op { B_NONE, B_SETUP, B_ATTACH, B_RUN, B_OPEN, B_RESTORE, B_VERIFY, B_FORGET, B_HISTORY, B_EXTRACT };
enum Mode { M_MISSING, M_ALL };               // вернуть только пропавшее или всё как было

constexpr int MAX_COPIES = 200, MAX_HISTORY = 100;
struct Past { u32 copy, mtime; u64 size; };   // файл в одной из копий

struct State {
    bool on = false;                          // копии настроены
    bool here = false;                        // диск с ними подключён
    bool sealed = false, sameDisk = false;
    char disk[64] = "";                       // имя диска
    u64 freeBytes = 0, usedBytes = 0;
    u32 copies[MAX_COPIES];                   // от новых к старым
    int n = 0;
    Op op = B_NONE;                           // что делается сейчас
    bool automatic = false;
    u64 done = 0, total = 0;
    u32 files = 0;
    char trouble[200] = "";                   // чем кончилось неудачное дело
    char note[200] = "";                      // чем кончилось удачное
    u32 seq = 0;                              // растёт, когда дело закончилось
};
void tick();                                  // из цикла интерфейса
State state();

// Все дела идут одно за другим в своём потоке. false - занято.
bool setup(const char* diskPath, const char* pass);          // новое хранилище на диске
bool attach(const char* folder, const char* pass);           // хранилище с прошлого раза или другого компьютера
bool run();
bool open(u32 copy);                          // показать копию папкой в Файлах
bool showing(fs::Node* n);                    // папка из открытой копии
bool restore(u32 copy, Mode mode);
bool verify(u32 copy);
bool forget(u32 copy);
void stop();
void turnOff();                               // копии на диске остаются

// Хранилище, которое уже лежит на диске: папка или пустая строка.
bool existing(const char* diskPath, char* folder, int cap, bool& sealed);

// Прежние версии файла из копий, читается в фоне: ready станет true.
bool history(const char* path);
bool historyReady(const char* path, Past* out, int& n);
bool extract(const char* path, u32 copy, const char* to);    // to - полный путь нового файла
const char* skipList();                       // папки верхнего уровня, которые не копируем, через \n
void setSkip(const char* list);
}
