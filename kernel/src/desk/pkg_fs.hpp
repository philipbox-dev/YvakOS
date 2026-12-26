// ЫвакОС - установка, сборка и удаление пакетов на диске.
#pragma once
#include "desk.hpp"
#include "pkg.hpp"

namespace yvak::desk {
// Куда встанет пакет, например "~/Приложения/Счётчик.yapp".
void pkgTarget(const pkg::Info& in, char* out, int cap);
bool pkgIsInstalled(const pkg::Info& in);
bool pkgInstall(const pkg::Package& p, char* err, int cap);
// Папка .yapp или .ytheme, файл .ytheme или .js. Возвращает путь к новому .ypk.
bool pkgBuild(fs::Node* src, char* out, int cap, char* err, int errCap);

struct PkgInstalled { char name[96]; char path[200]; int type; };
int  pkgList(PkgInstalled* out, int cap);
bool pkgRemove(const char* path);
}
