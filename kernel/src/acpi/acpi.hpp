// ЫвакОС - ACPI на uACPI: батарея, сеть питания, крышка, события встроенного
// контроллера. Поднимается фоновым потоком через 3 с после старта, выключается
// настройкой acpi.full=0 (тогда работает старый опрос из power.cpp).
#pragma once
#include "../types.h"

namespace yvak::acpi {
struct Battery {
    bool present = false;
    int  percent = -1;         // 0..100, -1 не знаем
    bool charging = false, discharging = false, critical = false;
    int  minutesLeft = -1;     // при разряде, -1 не знаем
    yvak::u32 designCap = 0, fullCap = 0, remainCap = 0, rate = 0, voltage = 0;   // мВ
    bool milliWatts = true;    // единицы ёмкости: мВт·ч или мА·ч
    char model[24] = {};
};

void start();
void disable();                       // acpi=off: start() поток не заводит
bool ready();
bool battery(Battery& out);    // false, если батареи нет или ACPI не поднялся
int  acPower();                // 1 от сети, 0 от батареи, -1 не знаем
int  lidOpen();                // 1 открыта, 0 закрыта, -1 крышки нет или не знаем
yvak::u32 lidGeneration();     // растёт при каждом событии крышки

// История заряда: точка раз в HISTORY_STEP_SEC, не больше HISTORY_MAX (12 часов).
// В байте процент (0..100), старший бит - шла зарядка. Порядок от старых к новым.
constexpr int HISTORY_STEP_SEC = 60, HISTORY_MAX = 720;
constexpr yvak::u8 HISTORY_CHARGING = 0x80;
// Подготовить компьютер к выключению: методы _PTS и _GTS платы и тип сна из _S5. Дольше limitMs
// не ждёт: разбор ACPI на чужой плате может и повиснуть. false - ACPI не поднят или не успел.
bool prepareOff(yvak::u32 limitMs, yvak::u8& typA, yvak::u8& typB);
int batteryHistory(yvak::u8* out, int max);
}
