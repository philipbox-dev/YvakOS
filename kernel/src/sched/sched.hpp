// ЫвакОС - планировщик: вытесняющая многозадачность (потоки ядра, round-robin).
#pragma once
#include "../cpu/interrupts.hpp"

namespace yvak::sched {

using Entry = void (*)();   // точка входа потока (не должна возвращаться)

void init();                                       // оформить текущий контекст как поток 0 (idle)
int  create(Entry fn);                             // создать поток ядра, вернуть id
void start();                                      // включить переключение по таймеру
void* onTimer(yvak::interrupts::Registers* r);     // переключение контекста (возвращает новый rsp)
void  setOwner(int id, void* owner);               // привязать владельца к потоку
void  setCr3(int id, yvak::u64 pml4Phys);          // адресное пространство потока (0 - ядро)
void* currentOwner();                              // владелец текущего потока
bool  resetThread(int id, Entry fn);               // переустановить контекст потока (kill)

int  threadCount();
int  current();

// ---- интроспекция для диспетчера задач ----
void setName(int id, const char* name);            // подписать поток (обрезается до вместимости)

// Сколько тиков таймера подряд поток держит процессор. По умолчанию 1 - чистая
// карусель, как было. Больше единицы нужно счётным задачам: языковая модель
// иначе получает лишь свою восьмую долю, и токен идёт 3,6 с вместо 0,6 с.
// Держать вес постоянно нельзя - интерфейс станет дёрганым, поэтому его
// поднимают на время счёта и возвращают обратно (см. ai/service.cpp).
void setWeight(int id, int slices);

struct ThreadInfo {
    const char* name;
    void* owner;
    yvak::u64 ticks;   // сколько тиков таймера поток был текущим
    bool used;
};
int  maxThreads();                                 // ёмкость статического массива потоков
bool info(int id, ThreadInfo* out);                // false, если id вне диапазона/не используется

} // namespace yvak::sched
