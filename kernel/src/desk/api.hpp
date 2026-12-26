// ЫвакОС - простой интерфейс рабочего стола для частей ядра, собранных без

#pragma once
#include "../types.h"

namespace yvak::deskapi {
bool launch(const char* appId, const char* arg = nullptr);
bool openPath(const char* path);
// Пасхалка по имени (dumay, kotletka, tux). В текстовой сборке окон нет - false.
bool pashalka(const char* id);
void notify(const char* title, const char* text, int kind = 0);
int  appCount();
const char* appId(int i);
const char* appName(int i);
const char* appDesc(int i);
void setDark(bool dark);
bool dark();
void setAccent(int i);
int  accent();
int  accentCount();
const char* accentName(int i);
void nextWallpaper();
const char* wallpaperName();
void lock();
void shutdown();
void reboot();
void screenshot();
int  windowCount();
const char* windowTitle(int i);
bool closeWindow(int i);
int  fps();
int  screenW();
int  screenH();
int  tzMinutes();
void setTzMinutes(int m);

bool passwordSet();
bool checkPassword(const char* p);
void setPassword(const char* p);
}
