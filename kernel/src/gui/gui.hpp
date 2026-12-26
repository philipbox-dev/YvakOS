// ЫвакОС - графическая оболочка: рабочий стол, окно-терминал, курсор мыши.
#pragma once
#include "../types.h"

namespace yvak::gui {
void init();
[[noreturn]] void run();

void launchIDE(const char* name, const char* src, int len);

void ideSetLang(int lang);

void launchFiles();

void launchTasks();

void launchSettings();

void launchRazum();

int redrawsPerSec();

yvak::u64 benchRedraw(int n);

void runScript(const char* src, int sink);

[[noreturn]] void workerA();
[[noreturn]] void workerB();
}
