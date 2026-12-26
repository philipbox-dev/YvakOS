// ЫвакОС - режим сенсорной панели (Мостех и любой сенсорный экран).
// Включается сам, если SMBIOS назвал Мостех или подключён сенсорный экран; в настройках
// можно включить или выключить насовсем. В режиме панели касание поля ввода выдвигает
// экранную клавиатуру, а на Мостехе после входа приходит приветствие с подсказками.
#pragma once
#include "../types.h"

namespace yvak::desk {
bool panelMode();
void panelInit();          // при создании рабочего стола
void panelAfterLogin();    // один раз после входа
void oskShow();            // app_osk.cpp
void bootReportTick();     // bootreport.cpp: YVAK-BOOT.txt на флешку
bool bootReportNow();      // то же сразу, по кнопке; false - флешка не записалась
void usbOverlayTick();     // usb_overlay.cpp: сводка USB сама, если 30 с нет ввода на панели
void selfTestDisks();      // selftest.cpp: прочитать все флешки и раздел EFI
void selfTestWritten(const char* name, const char* data, yvak::u64 len);
int  selfTestText(char* buf, int cap);   // итог самопроверки: хабы, сенсор, флешки
}
