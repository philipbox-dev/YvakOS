// ЫвакОС - драйвер Intel High Definition Audio (ICH6/ICH9 и совместимые).
#pragma once
#include "../types.h"

namespace yvak::hda {
bool init();

bool ready();
const char* name();

int deviceCount();
const char* deviceName(int i);
bool deviceIsGpu(int i);
int currentDevice();
bool select(int i);

[[noreturn]] void thread();

void pump();
void off();                              // остановить карту перед выключением

// Задержка вывода: сколько миллисекунд звука лежит впереди того, что играет карта.
// При недоливе драйвер сам прибавляет по 5 мс.
void setLatencyMs(yvak::u32 ms);
yvak::u32 latencyMs();
yvak::u32 underruns();
// Наушники в гнезде ноутбука: 1 вставлены, 0 нет, -1 датчика нет или ещё не смотрели.
int headphones();

yvak::u32 codecVendor();
int outputPin();
int outputDac();

yvak::u32 dbg(int i);

// Запись с входа карты: 48 кГц, 16 бит, стерео. Читать надо чаще, чем раз в 2 с,
// иначе старое выбрасывается (captureOverruns).
bool captureAvailable();
const char* captureInputName();
bool captureStart();
void captureStop();
bool capturing();
yvak::u32 captureRead(yvak::i16* out, yvak::u32 frames);
yvak::u32 capturePeak();        // пик с прошлого вызова, 0..32767
yvak::u32 captureOverruns();
yvak::u32 captureDmaPos();
}
