// ЫвакОС - пакеты .ypk: один файл с приложением, темой, виджетом или скриптом,
// которым можно поделиться. Здесь только разбор и проверка, файловой системы нет,
// чтобы всё это гонялось тестом на чужих и битых данных.
#pragma once
#include "../types.h"

namespace yvak::pkg {
constexpr int MAX_FILES = 512, MAX_FINDINGS = 64, PATH_LEN = 160, WHAT_LEN = 96;
constexpr u32 MAX_SIZE = 64u << 20;

enum Type { T_APP, T_THEME, T_WIDGET, T_SCRIPT, T_COUNT };
enum Level { LV_NONE = -1, LV_INFO, LV_WARN, LV_DANGER };

struct File { char path[PATH_LEN]; u32 off, size; bool text; };
struct Finding { int file, line, level; char what[WHAT_LEN]; };
struct Info {
    char name[64], author[64], version[24], desc[160];
    int  type;
    bool wantsDesk;
};
// Массивы files и findings выделяет вызывающий: MAX_FILES и MAX_FINDINGS штук.
struct Package {
    const u8* data;
    u32  size;
    Info info;
    File* files;
    int  nfiles;
    Finding* findings;
    int  nfindings;
    int  worst;
};

// nullptr, если пакет цел, иначе понятная человеку причина отказа.
const char* parse(const u8* data, u32 size, Package& p);
void scan(Package& p);
const char* typeName(int type);
const char* typeKey(int type);
}
