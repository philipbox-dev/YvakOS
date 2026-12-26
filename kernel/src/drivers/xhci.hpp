// ЫвакОС - USB-контроллер xHCI + HID (клавиатура/мышь). Запускается в своём потоке.
#pragma once
#include "../types.h"
namespace yvak::xhci {
void initSync();

bool rescanFor(yvak::u64 ms);
// Разобрать события ввода, пока потока USB ещё нет (меню при загрузке).
void pumpInput();
bool pending();
// Сколько в машине контроллеров USB 2.0 и старее: их порты нам не видны.
int legacyControllers();
[[noreturn]] void thread();

bool usbDiskPresent();
bool usbRead (yvak::u32 lba, void* buf, yvak::u32 count);
bool usbWrite(yvak::u32 lba, const void* buf, yvak::u32 count);
yvak::u64 usbBlocks();

// Счётчики флешки для сторожа загрузки: медленный или падающий диск видно по ним.
struct DiskStats {
    yvak::u64 requests, failed, retries, timeouts, totalMs, maxMs;
    int lastBadCc;
};
DiskStats diskStats();
// Состояние контроллера i для сторожа загрузки: USBSTS, где мы читаем кольцо событий и
// где его видит контроллер, лежит ли там неразобранное событие. false - такого нет.
struct HcState { yvak::u32 usbsts; int deq, hwDeq; bool pending; };
int  controllerCount();
bool controllerState(int i, HcState& out);

int  usbMaxDisks();
bool usbDiskAt(int i);
yvak::u64 usbDiskBlocks(int i);
yvak::u32 usbDiskGen(int i);
const char* usbDiskVendor(int i);
const char* usbDiskProduct(int i);
bool usbDiskRead (int i, yvak::u32 lba, void* buf, yvak::u32 count);
bool usbDiskWrite(int i, yvak::u32 lba, const void* buf, yvak::u32 count);
int devices();
int deviceType(int i);
int stage();
int cfgLen();
const char* dbgText();
// Сводка на одну страницу: каждое устройство строкой, ввод, накопители. Длина текста.
int summary(char* buf, int cap);
bool seenVendor(yvak::u16 vid);
bool hubSs(int i);                  // хаб USB 3.0
int hubDeadPorts(int i);            // портов, чей статус хаб так и не отдал
int failures(char* buf, int cap);   // строки сводки с отказом, вернёт их число
int reports();
int anyEvents();
int evType(int t);
int lastCC();
int unmatched();
int mainXfer();
int devSlot(int i);
int devDci(int i);
int devEpState(int i);
int devReportByte(int i, int b);
int devReportLen(int i);
int devInput(int i);
int devHc(int i);
int devReports(int i);
int devIfNum(int i);
bool devSecondary(int i);
int devTouchInfo(int i, int& contacts, int& pens, int& reportId, bool& absPointer);
// Описания отчётов HID, как их отдали устройства при подключении (для отчёта о загрузке).
int devVidPid(int i, yvak::u16& vid, yvak::u16& pid);
// Режим multitouch: 0 не нужен, 1 включён, 2 панель не приняла.
int devMode(int i);
// Корневой порт и маршрут через хабы (0 - прямо в корень).
int devRootPort(int i, yvak::u32& route);
int hubCount();
bool hubInfo(int i, yvak::u16& vid, yvak::u16& pid, int& rootPort, yvak::u32& route, int& tier, int& nports, yvak::u16& live);
int hidDescCount();
const yvak::u8* hidDesc(int i, yvak::u16& vid, yvak::u16& pid, int& ifNo, int& len);

bool pollHotplug(int& type, bool& attached);

// USB-звук (гарнитура или USB-карта, класс UAC1). Тип горячего подключения 5.
bool audioPresent();
const char* audioName();
yvak::u32 audioRate();
int audioChannels();
yvak::u32 audioPackets();
yvak::u32 audioUnderruns();
yvak::u32 audioErrors();
}
