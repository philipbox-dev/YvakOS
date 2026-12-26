// ЫвакОС - слой Linux и программы для него: установка, обновление, удаление.
// Вся работа в одном потоке, окно "Программы Linux" (desk/app_lxstore.cpp) только смотрит.
#pragma once
#include "../types.h"

namespace yvak::lxstore {
constexpr int MAX_APPS = 48;

struct App {
    char id[24];
    char name[64];
    char version[24];          // в каталоге
    char have[24];             // установленная, "" - не стоит
    char kind[32];
    char about[160];
    char sha[65];
    yvak::u64 size;            // сколько качать
    bool terminal;
};

enum What { W_NONE, W_CATALOG, W_ROOT, W_APP, W_REMOVE };
struct Progress {
    What what = W_NONE;
    char id[24] = {};          // какая программа, "" - сам слой
    yvak::u64 done = 0, total = 0;
};

// Прочитать, что стоит, и обновить каталог с сайта. Можно звать сколько угодно.
void refresh();
void installRoot();
// Архив yvakos-linux.zip с сайта или сам root.ylx.
void installRootFrom(const char* path);
void install(const char* id);
void remove(const char* id);
void removeRoot();
void cancel();

int  count();
bool at(int i, App& out);
bool find(const char* id, App& out);
Progress progress();
bool queued(const char* id);          // ждёт своей очереди; "" - сам слой
const char* lastError();              // "" - всё хорошо
void clearError();
bool catalogOnline();                 // каталог пришёл с сайта в этом запуске
yvak::u64 rootDownload();             // сколько весит слой
yvak::u64 rootBytes();                // сколько занимает на диске, 0 - пришёл с системой
bool rootOutdated();
yvak::u64 version();                  // растёт при любой перемене

struct LaunchInfo { char name[64]; char run[160]; char env[256]; char icon[32]; bool terminal; };
bool launchInfo(const char* id, LaunchInfo& out);
}
