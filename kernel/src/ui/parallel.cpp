// ЫвакОС - помощники сборки кадра. Они крутятся коротко после работы и засыпают, поэтому в
// простое ядра не греются.
//
// Раньше каждому помощнику доставалась своя полоса, и кадр ждал самую медленную. С тех пор
// как программы Linux заняли все ядра кроме нулевого, помощника регулярно вытеснял поток
// WebKit, и кадр стоял целый квант. Теперь куски раздаются по очереди: кто первый
// освободился, тот и берёт, а вызывающий поток сам доделывает то, что никто не взял.
#include "parallel.hpp"
#include "../cpu/smp.hpp"
#include "../sched/sched.hpp"

namespace yvak::ui::par {
namespace {
// Около 50 мкс кручения на Zen3 после работы, потом сон: кадр будит спящих сам (run), так
// что долго крутиться незачем. Раньше было 20000 (треть миллисекунды на каждого из семи
// помощников после каждого кадра) - ядра грелись впустую. Сон короткий (NAP_MS): если
// пробуждение разминулось с засыпанием, кадр подождёт не больше него.
constexpr u32 SPIN_BEFORE_NAP = 3000, SPIN_BEFORE_YIELD = 4000, NAP_MS = 5;
constexpr int PIECES_PER_SLOT = 3;

// Номер запуска в старших 32 битах, следующий кусок в младших. Один атомарный счётчик не
// даёт опоздавшему помощнику схватить кусок уже следующего запуска со старой задачей.
volatile u64 g_state = 0;
volatile int g_done = 0;
Job volatile g_job = nullptr;
void* volatile g_context = nullptr;
volatile int g_pieces = 0;
int g_slots = 1;
int g_helperTid[MAX_SLOTS] = {};
volatile int g_sleeping[MAX_SLOTS] = {};   // помощник спит или вот-вот уснёт

inline void relax() { asm volatile("pause"); }

// Берёт кусок запуска run. -1, если запуск уже другой или куски кончились.
int grab(u32 run) {
    u64 cur = __atomic_load_n(&g_state, __ATOMIC_ACQUIRE);
    for (;;) {
        if ((u32)(cur >> 32) != run) return -1;
        int piece = (int)(u32)cur;
        if (piece >= __atomic_load_n(&g_pieces, __ATOMIC_ACQUIRE)) return -1;
        if (__atomic_compare_exchange_n(&g_state, &cur, cur + 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return piece;
    }
}

// Задачу и контекст читаю только после удачного захвата: пока кусок не сдан, вызывающий
// не вернётся из run и не заведёт следующий запуск.
void work(u32 run, int worker) {
    for (int piece; (piece = grab(run)) >= 0;) {
        g_job(piece, worker, g_context);
        __atomic_add_fetch(&g_done, 1, __ATOMIC_ACQ_REL);
    }
}

void helper(int worker) {
    u32 seen = 0, idle = 0;
    for (;;) {
        u32 now = (u32)(__atomic_load_n(&g_state, __ATOMIC_ACQUIRE) >> 32);
        if (now == seen) {
            if (++idle <= SPIN_BEFORE_NAP) { relax(); continue; }
            // Сначала объявить сон, потом проверить ещё раз: либо мы видим новый запуск,
            // либо run видит наш флаг и будит.
            __atomic_store_n(&g_sleeping[worker], 1, __ATOMIC_SEQ_CST);
            if ((u32)(__atomic_load_n(&g_state, __ATOMIC_SEQ_CST) >> 32) == seen) sched::nap(NAP_MS);
            __atomic_store_n(&g_sleeping[worker], 0, __ATOMIC_RELEASE);
            continue;
        }
        seen = now;
        idle = 0;
        work(now, worker);
    }
}

void helper1() { helper(1); }
void helper2() { helper(2); }
void helper3() { helper(3); }
void helper4() { helper(4); }
void helper5() { helper(5); }
void helper6() { helper(6); }
void helper7() { helper(7); }
}

void start() {
    if (g_slots > 1) return;
    static const sched::Entry ENTRIES[] = { helper1, helper2, helper3, helper4, helper5, helper6, helper7 };
    static_assert(sizeof(ENTRIES) / sizeof(ENTRIES[0]) == MAX_SLOTS - 1, "по помощнику на слот");
    int wanted = smp::count() < MAX_SLOTS ? smp::count() : MAX_SLOTS;
    // Ядро 0 - интерфейс, USB и сеть: помощникам там делать нечего, они бы его и отнимали.
    int cpus = smp::count() > 32 ? 32 : smp::count();
    u32 mask = cpus <= 1 ? 1u : ((cpus == 32 ? ~0u : (1u << cpus) - 1) & ~1u);
    int made = 1;
    for (int i = 0; i + 1 < wanted; ++i) {
        int id = sched::create(ENTRIES[i], 128 * 1024);
        if (id < 0) break;
        g_helperTid[i + 1] = id;
        sched::setName(id, "Сборка кадра");
        sched::setCpuMask(id, mask);
        // Срочные: раньше их вытеснял любой поток WebKit, и кадр ждал по кванту на кусок.
        sched::setUrgent(id);
        ++made;
    }
    g_slots = made;
}

int slots() { return g_slots; }
int pieces() { return g_slots == 1 ? 1 : g_slots * PIECES_PER_SLOT; }

void run(Job job, void* context, int count) {
    if (g_slots == 1 || count <= 1) {
        for (int i = 0; i < count; ++i) job(i, 0, context);
        return;
    }
    u32 next = (u32)(__atomic_load_n(&g_state, __ATOMIC_ACQUIRE) >> 32) + 1;
    g_job = job;
    g_context = context;
    __atomic_store_n(&g_pieces, count, __ATOMIC_RELEASE);
    __atomic_store_n(&g_done, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_state, (u64)next << 32, __ATOMIC_SEQ_CST);
    for (int w = 1; w < g_slots; ++w)
        if (__atomic_load_n(&g_sleeping[w], __ATOMIC_SEQ_CST)) sched::wake(g_helperTid[w]);
    work(next, 0);
    u32 spins = 0;
    while (__atomic_load_n(&g_done, __ATOMIC_ACQUIRE) < count) {
        if (++spins > SPIN_BEFORE_YIELD) { sched::yield(); spins = 0; }
        else relax();
    }
}
}
