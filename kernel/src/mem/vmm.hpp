// ЫвакОС - VMM: адресные пространства процессов и отображение страниц.
#pragma once
#include "../types.h"

namespace yvak::vmm {
void init();
yvak::u64 kernelCr3();

yvak::u64 createSpace();
void freeSpace(yvak::u64 pml4Phys);

// Завести до n обнулённых страниц подряд с virt (заведённые пропускаются), за раз не больше
// FRESH_MAX и не дальше границы 2 МБ. Возвращает, сколько завела.
constexpr int FRESH_MAX = 32;
int mapUserFresh(yvak::u64 pml4Phys, yvak::u64 virt, int n);
yvak::u64 nextMapped(yvak::u64 pml4Phys, yvak::u64 v, yvak::u64 end);
void* mapUserPageIn(yvak::u64 pml4Phys, yvak::u64 virt);

void* mapUserPage(yvak::u64 virt);
// Страница программы по её адресу: указатель ядра на неё или nullptr, если её нет.
void* userPage(yvak::u64 pml4Phys, yvak::u64 virt);
// Убрать страницу программы и вернуть её в свободные. false - её и не было.
// Отобразить чужую (общую) страницу: при снятии она не освобождается.
// writable = false для кэша файлов и vDSO: страница общая для всех программ, и запись
// в неё одной меняла libc всем следующим.
bool mapUserShared(yvak::u64 pml4Phys, yvak::u64 virt, yvak::u64 phys, bool writable = true);
bool isSharedPage(yvak::u64 pml4Phys, yvak::u64 virt);
// Снять только общие страницы (их хозяин - объект), частные не трогать.
yvak::u64 unmapSharedRange(yvak::u64 pml4Phys, yvak::u64 start, yvak::u64 end);
bool unmapUserPage(yvak::u64 pml4Phys, yvak::u64 virt);
// Снять все страницы программы в [start, end), вернуть, сколько было.
yvak::u64 unmapUserRange(yvak::u64 pml4Phys, yvak::u64 start, yvak::u64 end);

void loadSpace(yvak::u64 pml4Phys);

bool sealModule(void* base, u64 code, u64 size);
void* mapMmio(yvak::u64 phys, yvak::u64 size);
// Запись с объединением для кадра: через некэшируемое отображение он шёл бы десятки мс.
// Читает запись 5 таблицы PAT и ставит там WC, если прошивка оставила другое.
yvak::u64 writeCombinePat();
void* mapWc(yvak::u64 phys, yvak::u64 size);
// Снять запрет исполнения (NX) с памяти ядра: машинный код, который собирает Python.
// Работает в адресном пространстве ядра, TLB сбрасывается на текущем ядре процессора.
bool makeExecutable(void* p, yvak::u64 len);
}
