// ЫвакОС - VMM: адресные пространства процессов и отображение страниц.
#pragma once
#include "../types.h"

namespace yvak::vmm {

void init();                 // запомнить корень таблиц ядра (звать один раз при загрузке)
yvak::u64 kernelCr3();       // физ. адрес PML4 ядра (общая верхняя половина)

// Своё адресное пространство процесса: возвращает физ. адрес нового PML4, у
// которого верхняя половина (ядро) общая, а нижняя (пользовательская) пустая.
// 0 - не хватило памяти.
yvak::u64 createSpace();
void freeSpace(yvak::u64 pml4Phys);   // освободить пользовательскую часть и сам PML4

// Отобразить свежую страницу virt в пространстве pml4Phys (present|rw|user).
// Возвращает HHDM-указатель на неё - для записи из ядра.
void* mapUserPageIn(yvak::u64 pml4Phys, yvak::u64 virt);

// То же, но в текущем адресном пространстве (совместимость).
void* mapUserPage(yvak::u64 virt);

void loadSpace(yvak::u64 pml4Phys);   // загрузить CR3 (0 - вернуться к ядру)

// Отобразить регистры MMIO устройства в пространство ядра как uncacheable.
void* mapMmio(yvak::u64 phys, yvak::u64 size);

} // namespace yvak::vmm
