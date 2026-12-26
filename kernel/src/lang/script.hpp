// YvakOS - YScript: a small Python-like language (English keywords).

#pragma once

namespace yvak::lang {
using Out = void (*)(const char*);

bool check(const char* src, Out out);

bool run(const char* src, Out out);

bool compileInfo(const char* src, Out out);

enum { YS_IDLE = 0, YS_RUNNING, YS_WAIT_INPUT, YS_WAIT_TIME, YS_DONE, YS_ERROR };

bool runStart(const char* src, Out out);
int  runStep();
bool active();
bool waitingInput();
void provideInput(const char* line);
void postEvent(int type, int a, int b);
void stop();
// Папка запущенного файла: из неё import берёт модули (по умолчанию корень).
void setBaseDir(const char* dir);
constexpr int MAX_THREADS = 8;
}
