// ЫвакОС - канал копировщика изнутри драйвера: завести, поставить объект c7b5 и
// гонять куски команд с ожиданием. Сам канал в nvidia_chan.cpp, работа в nvidia_ce.cpp.
#pragma once
#include "nvidia.hpp"

namespace yvak::nvidia {
// Завести канал, если его ещё нет. nullptr значит готов.
const char* chanEnsure(const Info& card, FwsecLog log);
// Объект копировщика на канале и SET_OBJECT на подканал 4.
const char* chanCopyObject(const Info& card, FwsecLog log);
// Кусок команд и ожидание конца. false - не дождались за timeoutMs, канал больше не трогаем.
bool chanRun(const yvak::u32* words, int n, yvak::u32 timeoutMs, yvak::u32* ms);
// Канал с копировщиком готов и ни разу не зависал.
bool chanReady();
bool chanStuck();
// Убрать упавший канал и завести заново вместе с объектом копировщика.
const char* chanReset(const Info& card, FwsecLog log);
// Для проб: страницы окна карты, их адреса в окне и состояние канала в журнал.
// Первые 0x200 байт системной страницы заняты семафорами, дальше свободно.
volatile yvak::u8* chanSysPage();
yvak::u64 chanSysPagePhys();
volatile yvak::u8* chanVramPage();
yvak::u64 chanSysPageVa();
yvak::u64 chanVramPageVa();
void chanLogState(FwsecLog log);
// Кадр на карте: где его видит процессор и где он в видеопамяти. Копировщику нужен второе.
void ceRegisterFrame(volatile yvak::u8* virt, yvak::u64 vram, yvak::u64 bytes);
}
