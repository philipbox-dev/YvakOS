// ЫвакОС - USB-контроллер xHCI + HID (клавиатура/мышь). Запускается в своём потоке.
#pragma once
#include "../types.h"
namespace yvak::xhci {
void initSync();              // синхронная инициализация (загрузка, до планировщика)
[[noreturn]] void thread();   // точка входа потока: (initSync если не был) + опрос устройств
// USB Mass Storage (загрузочная флешка) как блочное устройство (512-байтные секторы):
bool usbDiskPresent();
bool usbRead (yvak::u32 lba, void* buf, yvak::u32 count);
bool usbWrite(yvak::u32 lba, const void* buf, yvak::u32 count);
yvak::u64 usbBlocks();
int devices();                // сколько HID-устройств энумерировано
int deviceType(int i);        // 1 = клавиатура, 2 = мышь, 0 = нет
int stage();                  // докуда дошла инициализация (для отладки)
int cfgLen();                 // длина дескриптора конфигурации (отладка)
const char* dbgText();        // текст журнала отладки USB
int reports();                // сколько HID-отчётов получено
int anyEvents();              // сколько ВСЕГО событий контроллера
int evType(int t);            // счётчик событий типа t (32=Transfer, 34=PortStatus, 33=Command)
int lastCC();                 // код завершения последнего transfer-события (-1 = не было)
int unmatched();              // transfer-события, не попавшие ни в одно int-кольцо
int mainXfer();               // transfer-события, полученные в главном цикле (после энумерации)
int devSlot(int i);           // xHCI slot устройства i
int devDci(int i);            // DCI interrupt-эндпойнта устройства i
int devEpState(int i);        // состояние EP: 1=Running 2=Halted 3=Stopped 4=Error
int devReportByte(int i, int b); // байт b буфера отчёта устройства i
int devReportLen(int i);      // длина отчёта устройства i
int devInput(int i);          // 1 = подтверждённое устройство ввода (клава/мышь)
int devHc(int i);             // индекс xHCI-контроллера устройства i
int devReports(int i);        // сколько отчётов получено именно от устройства i

// Горячее подключение: забрать очередное событие "воткнули / выдернули".
// type: 1 = клавиатура, 2 = мышь, 3 = накопитель. false - очередь пуста.
bool pollHotplug(int& type, bool& attached);
}
