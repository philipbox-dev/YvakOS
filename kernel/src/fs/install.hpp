// ЫвакОС - Ыустановка: система с загрузочной флешки на диск компьютера.
// Диск стирается целиком: GPT, загрузчик BIOS, раздел EFI, YVAK, раздел данных exFAT.
#pragma once
#include "../types.h"

namespace yvak::install {
enum State { ST_IDLE, ST_RUNNING, ST_DONE, ST_FAILED };

int  sourceDev();                 // откуда ставим: диск, с которого загрузились
const char* refuse(int dst);      // почему на этот диск нельзя, nullptr - можно
bool start(int dst);              // в фоне; ход смотреть через state/stage/doneBytes
// Система загружена с флешки (USB), а не с диска компьютера.
bool runningLive();
// Первый диск, на который можно поставить (-1 - некуда).
int  firstTarget();
State state();
const char* stage();
const char* error();
yvak::u64 doneBytes();
yvak::u64 totalBytes();
}
