// ЫвакОС - Python (MicroPython 1.29 в ядре, kernel/third_party/micropython).
// Программа идёт в своём потоке ядра: долгий цикл не морозит рабочий стол.
// Вывод, ввод, файлы и окно ходят через поток рабочего стола (pump).
#pragma once
#include "../types.h"

namespace yvak::python {
using Out = void (*)(const char*);

enum Mode { RUN = 0, RUN_NATIVE = 1, RUN_MPY = 2, RUN_DEBUG = 3 };

// Запустить программу. name - имя файла для ошибок, dir - папка для import и open().
bool start(const char* src, u64 len, const char* name, const char* dir, int mode = RUN);
bool active();
bool waitingInput();
void provideInput(const char* line);
void stop();
// Код завершения последнего запуска: 0 закончилась, 1 ошибка, 2 остановлена.
int  lastResult();

// Забрать накопленный вывод программы (поток рабочего стола).
void drain(void (*out)(const char* s, int n));

// Проверка без запуска и сборка в .mpy (байт-код или x86-64). Только пока ничего не идёт.
bool check(const char* src, u64 len, const char* name, Out out);
bool compile(const char* src, u64 len, const char* name, const char* outPath, bool native, Out out);

// Отладка (RUN_DEBUG): точки останова по строкам главного файла. Менять можно и на ходу.
void setBreakpoints(const int* lines, int n);
// Программа стоит на строке: true, line и глобальные переменные ("имя = значение\n").
bool paused(int* line);
void pausedVars(char* out, int cap);
int  pauseCount();   // растёт с каждой паузой: шаг на ту же строку тоже новая пауза
void debugContinue();
void debugStep();

// Каждый проход цикла рабочего стола: запросы потока Python к окнам и файлам.
void pump();
}
