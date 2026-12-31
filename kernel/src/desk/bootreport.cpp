// ЫвакОС - отчёт о загрузке на флешку без единого нажатия.
// Через 20 с после запуска и ещё раз через 2 минуты в раздел EFI загрузочной флешки
// пишется YVAK-BOOT.txt: SMBIOS, таймер, сенсор, журнал USB и dmesg. Нужен там, где
// клавиатуры нет, а сенсор, может быть, ещё не заработал: вынул флешку и прочитал.
#include "panel.hpp"
#include "desk.hpp"
#include "../version.hpp"
#include "../drivers/board.hpp"
#include "../drivers/touch.hpp"
#include "../drivers/xhci.hpp"
#include "../drivers/hda.hpp"
#include "../audio/audio.hpp"
#include "../cpu/pit.hpp"
#include "../cpu/smp.hpp"
#include "../fs/mount.hpp"
#include "../lib/klog.hpp"
#include "../lib/mutex.hpp"
#include "../sched/sched.hpp"
#include "../lib/string.h"
#include "../ui/core.hpp"
#include "../ui/wm.hpp"

namespace yvak::desk {
namespace {
constexpr u64 FIRST_MS = 20000, SECOND_MS = 120000, THIRD_MS = 600000;
constexpr int CAP = 512 * 1024;

void add(char* b, const char* s) {
    int l = (int)strlen(b);
    for (int i = 0; s && s[i] && l < CAP - 1; ++i) b[l++] = s[i];
    b[l] = 0;
}
void addNum(char* b, u64 v) {
    char t[24]; int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    char o[24]; for (int i = 0; i < n; ++i) o[i] = t[n - 1 - i]; o[n] = 0;
    add(b, o);
}
void addHex(char* b, u32 v, int digits) {
    const char* h = "0123456789abcdef";
    char t[9]; int n = 0;
    for (int k = digits - 1; k >= 0; --k) t[n++] = h[(v >> (k * 4)) & 15];
    t[n] = 0;
    add(b, t);
}
void field(char* b, const char* name, const char* v) { add(b, name); add(b, ": \""); add(b, v); add(b, "\"\n"); }

Mutex g_writing;             // поток по времени и кнопка диагностики сенсора

bool write() {
    MutexGuard one(g_writing);
    char* b = static_cast<char*>(ui::allocBytes(CAP));
    if (!b) return false;
    b[0] = 0;
    selfTestDisks();
    add(b, YVAK_VERSION_FULL " - отчёт о загрузке\nс запуска, с: ");
    addNum(b, pit::ticks() / (pit::hz() ? pit::hz() : 1));
    {
        static char st[8192];
        selfTestText(st, sizeof(st));
        add(b, "\n\n"); add(b, st);
    }
    add(b, "\n\n--- SMBIOS ---\n");
    const smbios::Info& i = board::info();
    if (!board::known()) add(b, "таблиц нет\n");
    field(b, "производитель", i.sysVendor); field(b, "модель", i.product); field(b, "версия", i.version);
    field(b, "семейство", i.family); field(b, "плата", i.boardVendor); field(b, "имя платы", i.boardName);
    field(b, "прошивка", i.biosVendor); field(b, "версия прошивки", i.biosVersion);
    add(b, "корпус: "); addNum(b, (u64)i.chassis);
    add(b, board::mostech() ? "\nМостех: да\n" : "\nМостех: не опознан\n");
    add(b, "\n--- таймер и ядра ---\n");
    add(b, smp::bspTickActive() ? "тик: локальный APIC (8254 молчит)\n" : "тик: 8254\n");
    add(b, "ядер: "); addNum(b, (u64)smp::count());
    add(b, "\n\n--- сенсор ---\n");
    add(b, touch::present() ? "сенсор или абсолютный указатель: есть\n" : "сенсора нет\n");
    add(b, "событий касания: "); addNum(b, touch::count());
    add(b, panelMode() ? "\nрежим панели: включён\n" : "\nрежим панели: выключен\n");
    add(b, "\n--- звук ---\n");
    add(b, "HDA/cAVS: контроллеров "); addNum(b, (u64)hda::deviceCount());
    for (int k = 0; k < hda::deviceCount(); ++k) { add(b, k ? ", " : ": "); add(b, hda::deviceName(k)); }
    add(b, hda::ready() ? "\nHDA: работает, " : "\nHDA: не работает, "); add(b, hda::name());
    add(b, "\nUSB-звук: ");
    if (xhci::audioPresent()) {
        add(b, xhci::audioName()); add(b, ", "); addNum(b, xhci::audioRate()); add(b, " Гц, пакетов ");
        addNum(b, xhci::audioPackets()); add(b, ", недоливов "); addNum(b, xhci::audioUnderruns());
        add(b, ", ошибок "); addNum(b, xhci::audioErrors());
    } else add(b, "нет");
    add(b, "\nвыход: "); add(b, audio::output() == audio::OUT_USB ? "USB" : "HDA");
    add(b, ", громкость "); addNum(b, (u64)audio::volume()); add(b, audio::muted() ? "%, выключен\n" : "%\n");
    add(b, "\n--- USB ---\nустройств HID: "); addNum(b, (u64)xhci::devices()); add(b, "\n");
    for (int k = 0; k < xhci::devices(); ++k) {
        int t = xhci::deviceType(k);
        add(b, t == 1 ? "  клавиатура" : t == 2 ? "  мышь" : t == 3 ? "  сенсор или абсолютный указатель" : "  другое");
        u16 dv = 0, dp = 0; u32 rt = 0;
        xhci::devVidPid(k, dv, dp);
        add(b, " "); addHex(b, dv, 4); add(b, ":"); addHex(b, dp, 4);
        add(b, ", корень "); addNum(b, (u64)xhci::devRootPort(k, rt)); add(b, ", маршрут "); addHex(b, rt, 5);
        add(b, ", интерфейс "); addNum(b, (u64)(xhci::devIfNum(k) < 0 ? 0 : xhci::devIfNum(k)));
        if (xhci::devMode(k) == 1) add(b, ", multitouch включён");
        if (xhci::devMode(k) == 2) add(b, ", multitouch НЕ принят");
        if (xhci::devSecondary(k)) add(b, " (доп.)");
        int c = 0, pn = 0, rid = 0; bool absP = false;
        if (xhci::devTouchInfo(k, c, pn, rid, absP)) {
            add(b, absP ? ", абс. указатель" : ", пальцев "); if (!absP) addNum(b, (u64)c);
            add(b, ", перьев "); addNum(b, (u64)pn); add(b, ", отчёт "); addNum(b, (u64)rid);
        }
        add(b, ", отчётов пришло "); addNum(b, (u64)xhci::devReports(k));
        int rl = xhci::devReportLen(k);
        if (xhci::devReports(k) && rl > 0) {
            add(b, ", последний:");
            for (int j = 0; j < rl && j < 40; ++j) { add(b, " "); addHex(b, (u32)xhci::devReportByte(k, j), 2); }
        }
        add(b, "\n");
    }
    add(b, "\n--- хабы ---\n");
    for (int k = 0; k < xhci::hubCount(); ++k) {
        u16 hv = 0, hp = 0, live = 0; int rp = 0, tier = 0, np = 0; u32 rt = 0;
        if (!xhci::hubInfo(k, hv, hp, rp, rt, tier, np, live)) continue;
        add(b, "  "); addHex(b, hv, 4); add(b, ":"); addHex(b, hp, 4);
        add(b, " корень "); addNum(b, (u64)rp); add(b, ", маршрут "); addHex(b, rt, 5);
        add(b, ", уровень "); addNum(b, (u64)tier); add(b, ", портов "); addNum(b, (u64)np);
        add(b, ", заняты:");
        for (int q = 1; q <= np; ++q) if (live & (1u << q)) { add(b, " "); addNum(b, (u64)q); }
        add(b, "\n");
    }
    {
        static char sum[12288];
        xhci::summary(sum, sizeof(sum));
        add(b, "\n--- сводка USB ---\n"); add(b, sum);
    }
    add(b, "\n--- описания HID ---\n");
    for (int k = 0; k < xhci::hidDescCount(); ++k) {
        u16 vid = 0, pid = 0; int ifNo = 0, len = 0;
        const u8* d = xhci::hidDesc(k, vid, pid, ifNo, len);
        if (!d) continue;
        addHex(b, vid, 4); add(b, ":"); addHex(b, pid, 4); add(b, " интерфейс "); addNum(b, (u64)ifNo);
        add(b, ", байт "); addNum(b, (u64)len); add(b, "\n");
        for (int j = 0; j < len; ++j) { addHex(b, d[j], 2); add(b, (j & 15) == 15 ? "\n" : " "); }
        add(b, "\n");
    }
    add(b, "--- журнал xHCI ---\n"); add(b, xhci::dbgText());
    add(b, "\n\n--- dmesg ---\n"); add(b, klog::text());
    // Свой файл на каждую машину: иначе следующая панель затирает отчёт прошлой.
    char name[48] = "YVAK-BOOT-";
    {
        const char* src = i.boardName[0] && strcmp(i.boardName, "Default string") ? i.boardName : i.product;
        int n = (int)strlen(name);
        for (int k = 0; src && src[k] && n < 36; ++k) {
            char ch = src[k];
            bool ok = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-';
            if (ok) name[n++] = ch;
        }
        if (n == 10) { const char* u = "unknown"; while (*u) name[n++] = *u++; }
        const char* e = ".txt"; while (*e) name[n++] = *e++;
        name[n] = 0;
    }
    bool ok = mount::saveToBootEsp(name, b, strlen(b));
    mount::saveToBootEsp("YVAK-BOOT.txt", b, strlen(b));
    selfTestWritten(ok ? name : nullptr, b, strlen(b));
    klog::f(ok ? "отчёт о загрузке: %s на флешке\n" : "отчёт о загрузке: %s на флешку не записался\n", name);
    ui::freeBytes(b);
    return ok;
}
}

bool bootReportNow() { return write(); }

namespace {
volatile bool g_asked = false;
[[noreturn]] void reportThread() {
    for (;;) {
        if (g_asked) { g_asked = false; write(); }
        sched::nap(500);
    }
}

// Проверка флешек и запись отчёта занимают секунду и больше: в цикле интерфейса из-за них
// вставал весь стол. Потока не дали - пишем как раньше.
void ask() {
    static bool started = false;
    if (!started) {
        const int id = sched::create(reportThread, 128 * 1024);
        if (id < 0) { write(); return; }
        sched::setName(id, "Отчёт о загрузке");
        sched::setAnyCpu(id);
        started = true;
    }
    g_asked = true;
}
}

void bootReportTick() {
    static int done = 0;
    static u64 start = 0;
    u64 now = ui::wm::nowMs();
    if (!start) { start = now ? now : 1; return; }
    if (done == 0 && now - start >= FIRST_MS) { ask(); done = 1; }
    else if (done == 1 && now - start >= SECOND_MS) { ask(); done = 2; }
    else if (done == 2 && now - start >= THIRD_MS) { ask(); done = 3; }
}
}
