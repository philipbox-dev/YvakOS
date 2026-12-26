// ЫвакОС - батарея на экране: общее для панели у значка и раздела настроек.
#pragma once
#include "../ui/widgets.hpp"

namespace yvak::acpi { struct Battery; }

namespace yvak::desk {
using namespace yvak::ui;
void batteryStatusText(const acpi::Battery& b, char* out, int cap);
int  batteryWear(const acpi::Battery& b);               // проценты потери ёмкости
int  paintBatteryHeader(Painter& p, Rect r, const acpi::Battery& b);   // вернёт высоту
void paintBatteryGraph(Painter& p, Rect r);
void paintBatteryDetails(Painter& p, Rect r, const acpi::Battery& b);
int  batteryDetailsHeight(const acpi::Battery& b);
void quickBattery();                                     // панель у значка в панели задач
}
