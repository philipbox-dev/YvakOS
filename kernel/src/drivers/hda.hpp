// ЫвакОС - драйвер Intel High Definition Audio (ICH6/ICH9 и совместимые).
#pragma once
#include "../types.h"

namespace yvak::hda {

// Найти контроллер, поднять его, пройти кодек и запустить выходной поток.
// false - звуковой карты нет или путь до выхода не нашёлся.
bool init();

bool ready();
const char* name();          // что нашли, для показа в интерфейсе

// Выбор звукового выхода: контроллеров класса 04:03 в машине обычно несколько.
int deviceCount();                    // сколько нашли
const char* deviceName(int i);        // имя i-го ("AMD HDA (1022:1487)")
bool deviceIsGpu(int i);              // звук видеокарты: только HDMI/DP, аналога нет
int currentDevice();                  // индекс активного (-1 - звука нет)
bool select(int i);                   // переключиться; false - не завёлся

// Тело потока звука: держит кольцевой DMA-буфер заполненным.
[[noreturn]] void thread();

// Один проход доливки кольца. Нужен панике ядра: прерываний и планировщика там
// уже нет, а звук ошибки доиграть надо.
void pump();

// Диагностика для "О системе" и мастера первого запуска.
yvak::u32 codecVendor();     // vendor/device id кодека (0 - не найден)
int outputPin();             // nid пина, через который идёт звук (-1 - нет)
int outputDac();             // nid ЦАПа (-1 - нет)

// Снимок регистров контроллера для отладки (команда шелла "звук").
// 0 GCTL, 1 STATESTS, 2 CORBCTL, 3 RIRBCTL, 4 CORBWP, 5 CORBRP, 6 RIRBWP,
// 7 codec, 8 nwidgets, 9 LPIB, 10 SDCTL, 11 первый ответ RIRB
yvak::u32 dbg(int i);

} // namespace yvak::hda
