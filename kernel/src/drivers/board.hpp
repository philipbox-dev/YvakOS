// ЫвакОС - что это за компьютер: строки SMBIOS и знакомое железо.
#pragma once
#include "smbios.hpp"

namespace yvak::board {
// Адреса точек входа SMBIOS от загрузчика (физические, 0 - нет).
void init(u64 entry32, u64 entry64);
const smbios::Info& info();
bool known();                // SMBIOS прочитан
bool mostech();              // панель Мостех
bool hasHotkeyTable();       // Dell SMBIOS type 0xB2
int hotkeyCount();
const smbios::HotkeyEntry* hotkeyAt(int index);
// Короткое имя для "О системе" и журнала: "MOSTECH MT-OPS-i5" или пусто.
const char* name();
void logInfo();          // в журнал, когда он готов
}
