// ЫвакОС - планировщик: вытесняющая многозадачность (потоки ядра, round-robin).
#pragma once
#include "../cpu/interrupts.hpp"

namespace yvak::sched {
using Entry = void (*)();

void init();
int  create(Entry fn, yvak::u64 stackBytes = 0);
void start();
void* onTimer(yvak::interrupts::Registers* r);
void  setOwner(int id, void* owner);
void  setCr3(int id, yvak::u64 pml4Phys);
void  setFsBase(yvak::u64 v);            // TLS программы Linux у текущего потока
yvak::u64 fsBase();
void  setGsBase(yvak::u64 v);            // то же для GS
yvak::u64 gsBase();
yvak::u64 kernelStackTop(int id);
void* currentOwner();
bool  resetThread(int id, Entry fn);

int  threadCount();
const char* currentName();
bool stackOk();
int  current();

void yield();
// Отдать процессор и спать ms миллисекунд. Ждать чего угодно надо только так:
// hlt в потоке держит его квант, и соседи простаивают вместе с ним.
void nap(yvak::u32 ms = 1);
// То же, но не засыпать, если флаг уже стоит. Кто ставит флаг, потом зовёт wake.
void napUnless(const volatile bool& flag, yvak::u32 ms);
void* onYield(yvak::interrupts::Registers* r);

bool busy();

// Поток разрешено гонять на любом ядре. Только для того, что не лезет в файлы, окна и
// прочие структуры, рассчитанные на одно ядро.
void setAnyCpu(int id);
void setCpu(int id, int cpu);            // жить только на этом ядре
void setCpuMask(int id, yvak::u32 mask); // жить на ядрах из набора (бит на ядро)
void wake(int id);                       // прервать nap потока
int  addCpu(int cpu, yvak::u64 stackTop);   // завести простой для нового ядра

void setName(int id, const char* name);

// Учёт замков потока (lib/lock.hpp, lib/mutex.hpp): kind - HeldKind из lib/held_locks.hpp.
// noteLocked возвращает номер текущего потока.
int  noteLocked(void* lock, yvak::u8 kind);
void noteUnlocked(void* lock, yvak::u8 kind, int owner);
// Текущий поток снимают после ошибки в ядре: отпустить его замки. Сколько отпущено.
int  releaseHeld();

void setWeight(int id, int slices);
// Поток берётся раньше обычных, как только готов. Только для коротких работников, которые
// сами засыпают (помощники сборки кадра): иначе остальным на его ядре ничего не достанется.
void setUrgent(int id);

struct ThreadInfo {
    const char* name;
    void* owner;
    yvak::u64 ticks;
    int weight;
    bool used;
    bool idle;      // простой ядра: при подсчёте нагрузки это не работа
    bool onCpu;     // сейчас на каком-то ядре
    int held;       // сколько замков держит
    void* firstHeld;
};
int  maxThreads();
bool info(int id, ThreadInfo* out);

// Выборка для сторожа стола (lib/stallwatch): на каждом тике первого ядра - какой поток
// там работал, где (rip) и адреса возврата, найденные на его стеке. Без указателей кадра
// это догадка: на стеке ищутся числа, похожие на адреса кода ядра.
constexpr int SAMPLE_RET = 8, SAMPLE_RING = 2048;
struct CpuSample { yvak::u64 rip; int thread; yvak::u64 ret[SAMPLE_RET]; };
yvak::u64 sampleCount();                      // сколько записано с загрузки
bool sampleAt(yvak::u64 idx, CpuSample* out); // false - уже затёрта
// Где стоит поток, который сейчас не на ядре: rip и адреса возврата со стека.
bool threadPc(int id, CpuSample* out);

// Нагрузка в процентах с прошлого вызова с тем же prev. Простои всех ядер считаются
// простоем: раньше виджет знал только про поток 0 и на 32 ядрах рисовал 95%.
struct LoadProbe { yvak::u64 busy = 0, total = 0; };
int loadPct(LoadProbe& prev);
}
