// ЫвакОС - сторож стола, см. stallwatch.hpp.
#include "stallwatch.hpp"
#include "klog.hpp"
#include "topcount.hpp"
#include "../sched/sched.hpp"
#include "../fs/ramfs.hpp"
#include "mutex.hpp"
#include "../cpu/pit.hpp"
#include "../ui/wm.hpp"

namespace yvak::stallwatch {
namespace {
namespace wm = yvak::ui::wm;
constexpr unsigned POLL_MS = 50, REPORT_GAP_MS = 5000, LONG_STALL_MS = 3000;
constexpr int MAX_REPORTS = 40, TOP = 5, MAX_T = 1024;

u64 nowMs() { u64 hz = pit::hz() ? pit::hz() : 1000; return pit::ticks() * 1000 / hz; }

// Снимок на момент, когда стол последний раз был жив: от него считаются разницы.
struct Mark {
    u64 ms = 0, sample = 0;
    u64 ticks[MAX_T] = {};
};
Mark g_mark;
int g_reports = 0;
sched::CpuSample g_stallPc;   // где стоял поток стола в момент, когда заметили остановку
bool g_haveStallPc = false;
sched::CpuSample g_ownerPc;
bool g_haveOwnerPc = false;
int g_treeOwner = -1;          // и кто в этот момент держал общий замок ФС
u64 g_lastReport = 0;

void takeMark(u64 now) {
    g_mark.ms = now;
    g_mark.sample = sched::sampleCount();
    int n = sched::maxThreads() < MAX_T ? sched::maxThreads() : MAX_T;
    sched::ThreadInfo ti;
    for (int i = 0; i < n; ++i) g_mark.ticks[i] = sched::info(i, &ti) ? ti.ticks : 0;
}

const char* nameOf(int id) {
    sched::ThreadInfo ti;
    return sched::info(id, &ti) && ti.name && ti.name[0] ? ti.name : "?";
}

void logSamples() {
    topcount::Counter<64> threads, rips, rets;
    u64 end = sched::sampleCount(), total = 0;
    sched::CpuSample s;
    for (u64 i = g_mark.sample; i < end; ++i) {
        if (!sched::sampleAt(i, &s)) continue;
        ++total;
        threads.add((u64)s.thread);
        rips.add(s.rip);
        for (u64 r : s.ret) if (r) rets.add(r);
    }
    if (!total) { klog::f("стол:   выборок с ядра 0 нет\n"); return; }
    topcount::Entry top[TOP];
    int n = threads.top(top, TOP);
    for (int i = 0; i < n; ++i)
        klog::f("стол:   ядро 0: поток %d \"%s\" %u%%\n", (int)top[i].key, nameOf((int)top[i].key), (unsigned)(top[i].count * 100 / total));
    n = rips.top(top, TOP);
    for (int i = 0; i < n; ++i) klog::f("стол:   ядро 0 стояло на %p - %u раз\n", (void*)top[i].key, top[i].count);
    n = rets.top(top, TOP);
    for (int i = 0; i < n; ++i) klog::f("стол:   на стеке %p - %u раз\n", (void*)top[i].key, top[i].count);
}

// Кто больше всех работал на всех ядрах за это время (без простоев).
void logBusiest() {
    topcount::Counter<MAX_T> busy;
    int n = sched::maxThreads() < MAX_T ? sched::maxThreads() : MAX_T;
    sched::ThreadInfo ti;
    u64 all = 0;
    for (int i = 0; i < n; ++i) {
        if (!sched::info(i, &ti) || ti.idle || ti.ticks <= g_mark.ticks[i]) continue;
        u64 d = ti.ticks - g_mark.ticks[i];
        busy.add((u64)i, (u32)d);
        all += d;
    }
    topcount::Entry top[TOP];
    int k = busy.top(top, TOP);
    klog::f("стол:   все ядра: работы %u тиков\n", (unsigned)all);
    for (int i = 0; i < k; ++i) klog::f("стол:   поток %d \"%s\" %u тиков\n", (int)top[i].key, nameOf((int)top[i].key), top[i].count);
}

void report(const char* what, u64 ms, const wm::StallProbe& p) {
    u64 now = nowMs();
    if (g_reports >= MAX_REPORTS || (g_lastReport && now - g_lastReport < REPORT_GAP_MS)) return;
    g_lastReport = now;
    ++g_reports;
    klog::f("стол: %s %u мс (кадров вышло %u, ждёт показа %d, карта готова %d)\n", what, (unsigned)ms,
            (unsigned)p.flushes, (int)p.damagePending, (int)p.frameReady);
    sched::CpuSample pc;
    bool have = sched::threadPc(p.thread, &pc);
    if (!have && g_haveStallPc) { pc = g_stallPc; have = true; }
    if (have)
        klog::f("стол:   поток стола %d не на ядре: %p, стек %p %p %p %p %p %p %p %p\n", p.thread, (void*)pc.rip, (void*)pc.ret[0], (void*)pc.ret[1],
                (void*)pc.ret[2], (void*)pc.ret[3], (void*)pc.ret[4], (void*)pc.ret[5], (void*)pc.ret[6], (void*)pc.ret[7]);
    if (const int o = g_treeOwner; o >= 0) {
        klog::f("стол:   замок ФС держал поток %d \"%s\"\n", o, nameOf(o));
        if (g_haveOwnerPc) for (int i = 0; i < sched::SAMPLE_RET; i += 4)
            klog::f("стол:     он на %p, стек %p %p %p %p\n", (void*)g_ownerPc.rip, (void*)g_ownerPc.ret[i], (void*)g_ownerPc.ret[i + 1], (void*)g_ownerPc.ret[i + 2], (void*)g_ownerPc.ret[i + 3]);
    }
    sched::ThreadInfo ti;
    if (sched::info(p.thread, &ti) && ti.held) klog::f("стол:   поток стола держит замков: %d, первый %p\n", ti.held, ti.firstHeld);
    logSamples();
    logBusiest();
}

// Остановку пишем, когда стол ожил (с полной длиной), а если не оживает - через
// LONG_STALL_MS, чтобы в журнале было хоть что-то и при намертво вставшем столе.
[[noreturn]] void thread() {
    wm::StallProbe p{}, last{}, atStall{};
    wm::stallProbe(last);
    takeMark(nowMs());
    u64 aliveMs = nowMs(), flushMs = nowMs();
    bool stalled = false, reported = false, loopStopped = false;
    for (;;) {
        sched::nap(POLL_MS);
        u64 now = nowMs();
        wm::stallProbe(p);
        bool stepping = p.beat != last.beat;
        bool flushing = p.flushes != last.flushes || !p.damagePending;
        if (stepping) aliveMs = now;
        if (flushing) flushMs = now;
        u64 from = aliveMs < flushMs ? aliveMs : flushMs;
        if (stepping && flushing) {
            if (stalled && !reported) report(loopStopped ? "цикл интерфейса стоял" : "кадр не выходил на экран", now - g_mark.ms, atStall);
            else if (reported) klog::f("стол: снова идёт, стоял %u мс\n", (unsigned)(now - g_mark.ms));
            stalled = reported = false;
            g_haveStallPc = false;
            takeMark(now);
        } else if (now - from >= STALL_MS) {
            if (!stalled) { stalled = true; atStall = p; loopStopped = !stepping; g_haveStallPc = sched::threadPc(p.thread, &g_stallPc); g_treeOwner = fs::treeLock().owner; g_haveOwnerPc = g_treeOwner >= 0 && g_treeOwner != p.thread && sched::threadPc(g_treeOwner, &g_ownerPc); }
            if (!reported && now - from >= LONG_STALL_MS) {
                report(!stepping ? "цикл интерфейса стоит уже" : "кадр не выходит на экран уже", now - g_mark.ms, p);
                reported = true;
            }
        }
        last = p;
    }
}
}  // namespace

void start() {
    int id = sched::create(thread, 64 * 1024);
    if (id < 0) return;
    sched::setName(id, "Сторож стола");
    sched::setCpuMask(id, ~1u);   // не на ядре 0: оно может быть занято тем, что мы ищем
}
}  // namespace yvak::stallwatch
