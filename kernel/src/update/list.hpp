// ЫвакОС - список файлов системы: что пришло с обновлением, что уже лежит на диске и
// какой станет настройка загрузчика. Без зависимостей от ядра (tests/test_update.cpp).
//
// Файлы на разделе EFI не переписываются. Новое ложится рядом в os/ под именем из своей
// суммы, неизменившееся остаётся на месте, и только в конце меняется limine.conf. До этой
// записи работает старая система, после неё новая, а прошлая остаётся вторым пунктом.
#pragma once
#include "../types.h"

namespace yvak::update {
constexpr int MAX_FILES = 512, NAME_CAP = 96;
constexpr const char* FRESH_LIST = "os/files.txt";       // список, с которым система встала на диск

enum Kind : u8 { K_FILE, K_BASE, K_CONF, K_IDX, K_HEAD };

struct Item {
    Kind kind = K_FILE;
    u8 sha[32] = {};
    u64 size = 0, off = 0;       // off - место внутри образа
    char name[NAME_CAP] = {};    // как файл зовётся в выпуске
    char path[NAME_CAP] = {};    // где он на разделе EFI
    bool have = false;           // уже лежит там
};

struct List {
    char version[16] = {}, edition[16] = {};
    char url[256] = {}, news[256] = {};
    u64 build = 0, iso = 0;
    int n = 0;
    Item f[MAX_FILES];
};

bool parse(const char* text, u64 len, List& out);
const Item* find(const List& l, const char* name);
const Item* first(const List& l, Kind k);

// Куда положить каждый файл новой системы. cur - что стоит, может быть nullptr.
// Возвращает, сколько байт надо докачать.
u64 plan(List& next, const List* cur);

// Тексты для раздела EFI. Возвращают длину, -1 - не вышло, писать нельзя.
i64 renderList(const List& l, char* out, u64 cap);
i64 renderIdx(const List& l, const char* idx, u64 len, char* out, u64 cap);
// conf - шаблон из выпуска, old - нынешний limine.conf (первый пункт станет "прошлой
// версией", разрешение экрана и свои слова cmdline переедут), oldList - его список.
i64 renderConf(const List& next, const char* conf, u64 len, const char* old, u64 oldLen,
               const List* oldList, char* out, u64 cap);
// Поменять местами первый и второй пункты меню.
i64 renderSwap(const char* conf, u64 len, char* out, u64 cap);
bool hasPrevious(const char* conf, u64 len);
// Второй ли пункт меню запущен: listPath - слово files= из строки загрузчика.
bool runsSecond(const char* conf, u64 len, const char* listPath);
// Меню без прошлой версии: её файлы убраны, чтобы хватило места.
i64 renderSingle(const char* conf, u64 len, char* out, u64 cap);
i64 renderTimeout(const char* conf, u64 len, int seconds, char* out, u64 cap);

// Слово вида key=значение из строки загрузчика.
bool word(const char* cmdline, const char* key, char* out, int cap);
void hex(const u8 sha[32], char out[65]);
}
