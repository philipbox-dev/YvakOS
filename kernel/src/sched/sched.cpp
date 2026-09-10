// ЫвакОС - реализация планировщика.
//
// Переключение контекста использует механизм прерываний: обработчик IRQ сохраняет
// все регистры в структуру Registers на стеке потока. onTimer() сохраняет указатель
// стека текущего потока и возвращает указатель стека следующего; эпилог в isr.S
// загружает его (mov %rax,%rsp) и делает iretq - так управление переходит к другому
// потоку.
#include "sched.hpp"
#include "../mem/heap.hpp"
#include "../cpu/gdt.hpp"
#include "../mem/vmm.hpp"
#include "../cpu/fpu.hpp"
#include "../lib/string.h"

namespace yvak::sched {

using yvak::u64;
using Registers = yvak::interrupts::Registers;

namespace {

constexpr int  MAX_THREADS = 16;
constexpr u64  STACK_SIZE = 32 * 1024;   // 32 КиБ на поток

constexpr int kNameCap = 40;

struct Thread {
    u64  rsp = 0;          // сохранённый указатель стека (на Registers)
    void* stack = nullptr; // база выделенного стека
    u64  kstackTop = 0;    // вершина стека ядра (для TSS.rsp0 при ring3->ring0)
    void* owner = nullptr; // владелец (например, процесс)
    u64  cr3 = 0;          // корень таблиц потока (0 - общее пространство ядра)
    bool used = false;
    char name[kNameCap] = "";  // подпись для диспетчера задач
    u64  ticks = 0;             // сколько тиков таймера поток был текущим
    int  weight = 1;            // сколько тиков подряд держит процессор
    // Состояние FPU/SSE. Ядро им почти не пользуется, но модуль ai считает
    // моделью во float, и его поток обязан пережить вытеснение таймером.
    alignas(fpu::STATE_ALIGN) u8 fpuState[fpu::STATE_SIZE] = {};
};

Thread g_threads[MAX_THREADS];
int  g_count = 0;
int  g_current = 0;
int  g_slice = 0;            // сколько тиков текущий поток уже отработал подряд
bool g_enabled = false;

} // namespace

void init() {
    // Поток 0 - текущий контекст ядра (станет idle). Его rsp заполнится при
    // первом тике таймера автоматически.
    g_threads[0].used = true;
    g_threads[0].rsp = 0;
    g_threads[0].kstackTop = gdt::kernelStackTop();
    g_count = 1;
    g_current = 0;
    if (fpu::available()) fpu::initState(g_threads[0].fpuState);
    setName(0, "ядро (простой)");
}

int create(Entry fn) {
    if (g_count >= MAX_THREADS) return -1;

    void* stack = heap::kmalloc(STACK_SIZE);
    if (!stack) return -1;

    u64 top = (reinterpret_cast<u64>(stack) + STACK_SIZE) & ~(u64)0xF;
    auto* frame = reinterpret_cast<Registers*>(top - sizeof(Registers));
    memset(frame, 0, sizeof(Registers));

    frame->rip    = reinterpret_cast<u64>(fn);
    frame->cs     = 0x08;          // код ядра
    frame->ss     = 0x10;          // данные ядра
    frame->rflags = 0x202;         // IF=1 (прерывания включены)
    frame->rsp    = top;           // стек потока
    frame->vector = 0;
    frame->error_code = 0;

    int id = g_count++;
    g_threads[id].stack = stack;
    g_threads[id].rsp = reinterpret_cast<u64>(frame);
    g_threads[id].kstackTop = top;
    g_threads[id].owner = nullptr;
    g_threads[id].used = true;
    if (fpu::available()) fpu::initState(g_threads[id].fpuState);
    return id;
}

void start() { g_enabled = true; }

// Переустановить контекст потока id на свежий вход в fn (для "убийства" зависшей
// программы кольца 3). Нельзя применять к текущему потоку. Кадр строится заново на
// том же стеке; старый (ring3) контекст отбрасывается.
bool resetThread(int id, Entry fn) {
    if (id <= 0 || id >= g_count || !g_threads[id].used || id == g_current) return false;
    void* stack = g_threads[id].stack;
    if (!stack) return false;
    u64 flags; asm volatile("pushfq; pop %0; cli" : "=r"(flags));
    u64 top = (reinterpret_cast<u64>(stack) + STACK_SIZE) & ~(u64)0xF;
    auto* frame = reinterpret_cast<Registers*>(top - sizeof(Registers));
    memset(frame, 0, sizeof(Registers));
    frame->rip = reinterpret_cast<u64>(fn);
    frame->cs = 0x08; frame->ss = 0x10; frame->rflags = 0x202; frame->rsp = top;
    g_threads[id].rsp = reinterpret_cast<u64>(frame);
    g_threads[id].kstackTop = top;
    if (flags & (1u << 9)) asm volatile("sti");
    return true;
}

void  setOwner(int id, void* owner) { if (id >= 0 && id < g_count) g_threads[id].owner = owner; }
void  setCr3(int id, u64 pml4Phys) { if (id >= 0 && id < g_count) g_threads[id].cr3 = pml4Phys; }
void* currentOwner() { return g_threads[g_current].owner; }

void* onTimer(Registers* r) {
    g_threads[g_current].ticks++;   // поток был текущим весь этот тик
    if (!g_enabled || g_count < 2) return r;

    // Поток с весом больше единицы удерживает процессор несколько тиков подряд.
    if (++g_slice < g_threads[g_current].weight) return r;
    g_slice = 0;

    // Сохранить контекст текущего потока.
    g_threads[g_current].rsp = reinterpret_cast<u64>(r);
    if (fpu::available()) fpu::save(g_threads[g_current].fpuState);

    // Выбрать следующий используемый поток (round-robin).
    int n = g_current;
    do { n = (n + 1) % g_count; } while (!g_threads[n].used);
    g_current = n;

    if (fpu::available()) fpu::restore(g_threads[n].fpuState);

    // Стек ядра для прерываний/системных вызовов из кольца 3 этого потока.
    gdt::setKernelStack(g_threads[n].kstackTop);

    // Адресное пространство потока. Ядро в верхней половине общее у всех, поэтому
    // сменить CR3 прямо здесь безопасно: этот код, стек прерывания и стек нового
    // потока лежат в верхней половине и остаются на месте.
    vmm::loadSpace(g_threads[n].cr3);

    return reinterpret_cast<void*>(g_threads[n].rsp);
}

int threadCount() { return g_count; }
int current()     { return g_current; }

void setName(int id, const char* name) {
    if (id < 0 || id >= g_count || !name) return;
    int i = 0;
    for (; i < kNameCap - 1 && name[i]; ++i) g_threads[id].name[i] = name[i];
    g_threads[id].name[i] = 0;
}

void setWeight(int id, int slices) {
    if (id < 0 || id >= g_count) return;
    if (slices < 1) slices = 1;
    if (slices > 16) slices = 16;      // совсем зажимать остальных не даём
    g_threads[id].weight = slices;
}

int maxThreads() { return MAX_THREADS; }

bool info(int id, ThreadInfo* out) {
    if (id < 0 || id >= g_count || !g_threads[id].used || !out) return false;
    out->name  = g_threads[id].name;
    out->owner = g_threads[id].owner;
    out->ticks = g_threads[id].ticks;
    out->used  = g_threads[id].used;
    return true;
}

} // namespace yvak::sched
