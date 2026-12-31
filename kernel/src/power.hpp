// ЫвакОС - управление питанием: перезагрузка и выключение (ACPI S5).
#pragma once
#include "types.h"

namespace yvak::power {
struct SciEvent {
    yvak::u16 pm1;
    yvak::u64 gpe;
    int ecQuery;        // номер _Qxx от встроенного контроллера, -1 если событие не от EC
};

void init(yvak::u64 rsdpPhys);
bool acpiReady();
yvak::u16 sciIrq();
bool pollSciEvent(SciEvent& out);
// Опрос событий ACPI и EC; звать часто, сам ограничивает себя 20 разами в секунду.
void pollEvents();
// Короткое нажатие кнопки питания. Читать часто: событие снимается при чтении.
bool buttonPressed();
// Таймер ACPI (3,579545 МГц): есть почти на любом x86 и не зависит от 8254.
// pmTimerPort() 0, если его нет. pmTimerRead() возвращает счётчик, 24 или 32 бита.
constexpr yvak::u32 PM_TIMER_HZ = 3579545;
yvak::u16 pmTimerPort();
yvak::u32 pmTimerBits();
yvak::u32 pmTimerRead();
// Ждать столько микросекунд по таймеру ACPI. false, если таймера нет.
bool pmDelayUs(yvak::u64 us);
// Для uACPI (acpi/): физический адрес RSDP, отображение без кэша, передача событий.
yvak::u64 rsdpPhys();
// Перейти в режим ACPI. Звать до xhci/usb2, сразу после init.
void enterAcpiMode();
const char* acpiModeText();
void logOff();                          // чем будем выключать, строкой в журнал
void* mapAcpi(yvak::u64 pa, yvak::u64 len);
// После этого pollEvents молчит, а кнопку питания сообщает uACPI через notePowerButton.
void handOverEvents();
void notePowerButton();
void noteEcEvent(int q);
[[noreturn]] void reboot();
[[noreturn]] void shutdown();
}
