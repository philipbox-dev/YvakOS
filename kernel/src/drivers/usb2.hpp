// ЫвакОС - USB 2.0 и 1.1 на старых чипсетах (EHCI + компаньоны UHCI, без xHCI):
// флешки, клавиатуры, мыши, хабы, Bluetooth. Например, Dell Precision M6400 (ICH9M): там xHCI
// нет вовсе. На чипсетах Intel с 5-й серии порты EHCI целиком стоят за внутренним хабом.
#pragma once
#include "../types.h"

namespace yvak::usb2 {
// Найти контроллеры, забрать их у BIOS и опросить порты. Зовётся при загрузке.
void init();
// Опрашивать порты ms миллисекунд или пока не появится новый накопитель (true).
bool rescanFor(yvak::u64 ms);
int  controllers();
int  devices();                   // опознанных устройств сейчас
// Поток USB 2.0: опрос клавиатур и мышей, подключение и отключение устройств.
[[noreturn]] void thread();
// Опрос клавиатур и мышей, пока потока ещё нет (меню при загрузке).
void pumpInput();

constexpr int MAX_DISKS = 4;
bool diskAt(int i);
yvak::u64 diskBlocks(int i);
yvak::u32 diskGen(int i);
const char* diskVendor(int i);
const char* diskProduct(int i);
bool diskRead(int i, yvak::u32 lba, void* buf, yvak::u32 count);
bool diskWrite(int i, yvak::u32 lba, const void* buf, yvak::u32 count);

// Как отвечают накопители: для экрана сторожа загрузки.
struct DiskStats { yvak::u32 requests, failed, retries, lineErrors, maxMs; yvak::u64 totalMs; };
DiskStats diskStats();

// Сводка для команды usb: контроллеры и устройства, по строке. Длина текста.
int summary(char* buf, int cap);
}
