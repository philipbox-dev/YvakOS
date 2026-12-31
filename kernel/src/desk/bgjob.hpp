// ЫвакОС - долгая работа не в потоке интерфейса: обход диска, поиск, сравнение файлов.
// Хозяин держит указатель, пока окно открыто, и отдаёт его bgRelease. Удалит работу тот,
// кто закончит последним.
#pragma once
#include "../types.h"

namespace yvak::desk {
struct BgJob {
    virtual ~BgJob() {}
    virtual void run() = 0;
    bool finished() const { return state == 2; }
    volatile bool stop = false;          // run() проверяет и выходит
    volatile int state = 0;              // 0 ждёт, 1 идёт, 2 готово
    bool orphan = false;
    BgJob* next = nullptr;
};
bool bgStart(BgJob* j);
void bgRelease(BgJob* j);
}
