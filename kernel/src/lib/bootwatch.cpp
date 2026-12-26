// ЫвакОС - сторож загрузки, см. bootwatch.hpp.
#include "bootwatch.hpp"
#include "klog.hpp"
#include "../console.hpp"
#include "../framebuffer.hpp"
#include "../sched/sched.hpp"
#include "../cpu/pit.hpp"
#include "../drivers/xhci.hpp"
#include "../drivers/usb2.hpp"

namespace yvak::bootwatch {
namespace {
volatile bool g_done = false;
constexpr int LOG_LINES = 34, MAX_SHOWN = 48, REPEAT_MS = 10000;

void putNum(char* b, int& k, u64 v) {
    char d[24]; int n = 0;
    do { d[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) b[k++] = d[--n];
}
void putStr(char* b, int& k, const char* s, int cap) { while (*s && k < cap) b[k++] = *s++; }

void logTail() {
    const char* t = klog::text();
    const char* e = t; while (*e) ++e;
    const char* p = e; int lines = 0;
    while (p > t && lines < LOG_LINES) { --p; if (*p == '\n') ++lines; }
    if (p > t) ++p;
    char line[200];
    while (*p) {
        int k = 0;
        while (*p && *p != '\n' && k < 190) line[k++] = *p++;
        while (*p && *p != '\n') ++p;
        if (*p == '\n') ++p;
        line[k] = 0;
        console::println(line);
    }
}

// Все потоки, кроме простоев (при загрузке их с десяток). Застрявший обычно на ядре
// или держит замки, а тики между двумя снимками экрана показывают, кто крутится.
void threads() {
    console::println("");
    console::println("Потоки (тики, на ядре, замков):");
    char line[200];
    int shown = 0;
    for (int id = 0; id < sched::threadCount() && shown < MAX_SHOWN; ++id) {
        sched::ThreadInfo ti;
        if (!sched::info(id, &ti) || ti.idle) continue;
        int k = 0;
        putNum(line, k, (u64)id); line[k++] = ' ';
        putStr(line, k, ti.name ? ti.name : "?", 60);
        line[k++] = ' '; putNum(line, k, ti.ticks);
        putStr(line, k, ti.onCpu ? " на ядре" : "", 120);
        if (ti.held) { putStr(line, k, " замков ", 140); putNum(line, k, (u64)ti.held); }
        line[k] = 0;
        console::println(line);
        ++shown;
    }
}

// Флешка по USB: если запросы падают или ждут секундами, загрузка ползёт из-за неё.
void disk() {
    xhci::DiskStats d = xhci::diskStats();
    char line[420];      // кириллица: два байта на букву
    int k = 0;
    putStr(line, k, "Флешка: запросов ", 390); putNum(line, k, d.requests);
    putStr(line, k, ", не прошло ", 390); putNum(line, k, d.failed);
    putStr(line, k, ", повторов ", 390); putNum(line, k, d.retries);
    putStr(line, k, ", таймаутов ", 390); putNum(line, k, d.timeouts);
    putStr(line, k, ", в среднем ", 390); putNum(line, k, d.requests ? d.totalMs / d.requests : 0);
    putStr(line, k, " мс, дольше всего ", 390); putNum(line, k, d.maxMs);
    putStr(line, k, " мс, последний плохой код ", 390); putNum(line, k, (u64)(d.lastBadCc < 0 ? 999 : d.lastBadCc));
    line[k] = 0;
    console::println("");
    console::println(line);
    if (usb2::controllers()) {
        usb2::DiskStats o = usb2::diskStats();
        k = 0;
        putStr(line, k, "Флешка USB 2.0: запросов ", 390); putNum(line, k, o.requests);
        putStr(line, k, ", не прошло ", 390); putNum(line, k, o.failed);
        putStr(line, k, ", повторов ", 390); putNum(line, k, o.retries);
        putStr(line, k, ", сбоев линии ", 390); putNum(line, k, o.lineErrors);
        putStr(line, k, ", всего ", 390); putNum(line, k, o.totalMs);
        putStr(line, k, " мс, дольше всего ", 390); putNum(line, k, o.maxMs);
        putStr(line, k, " мс", 390);
        line[k] = 0;
        console::println(line);
    }
    // Контроллеры: если флешка и хаб молчат вместе, встал весь контроллер. USBSTS бит 0 -
    // остановлен, 2 - ошибка шины памяти, 12 - внутренняя ошибка; событие лежит, а мы
    // его не берём - значит, кольцо разбирает не тот, кто ждёт.
    for (int i = 0; i < xhci::controllerCount(); ++i) {
        xhci::HcState s;
        if (!xhci::controllerState(i, s)) continue;
        static const char HEX[] = "0123456789abcdef";
        k = 0;
        putStr(line, k, "USB ", 390); putNum(line, k, (u64)i);
        putStr(line, k, ": USBSTS ", 390);
        for (int sh = 28; sh >= 0; sh -= 4) line[k++] = HEX[(s.usbsts >> sh) & 15];
        putStr(line, k, ", кольцо у нас ", 390); putNum(line, k, (u64)s.deq);
        putStr(line, k, ", у контроллера ", 390); putNum(line, k, (u64)s.hwDeq);
        putStr(line, k, s.pending ? ", событие ждёт разбора" : ", событий нет", 390);
        line[k] = 0;
        console::println(line);
    }
}

void paint(u64 now) {
    const auto& f = fb::get();
    console::init(16, 16, f.width - 32, f.height - 32, 0xF2F2F2, 0x14181F);
    console::clear();
    console::print("Загрузка не закончилась за ");
    console::printDec(now / 1000);
    console::println(" с. Сфотографируйте этот экран и пришлите: по нему видно, где встало.");
    console::println("");
    logTail();
    disk();
    threads();
    fb::present();
}

[[noreturn]] void thread() {
    u64 shownAt = 0;
    for (;;) {
        sched::nap(1000);
        if (g_done) { for (;;) sched::nap(60000); }
        u64 now = pit::ticks();
        if (now < WAIT_MS) continue;
        if (shownAt && now - shownAt < REPEAT_MS) continue;
        // Заставка с шестернёй рисует из таймера: снимаем её, иначе затрёт текст.
        pit::setHook(nullptr);
        paint(now);
        shownAt = now;
    }
}
}

void start() {
    int id = sched::create(thread, 64 * 1024);
    if (id >= 0) sched::setName(id, "Сторож загрузки");
}
void done() { g_done = true; }
}
