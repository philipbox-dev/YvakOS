// ЫвакОС - самопроверка при загрузке: хабы, флешка, сенсор.
//
// На панели без клавиатуры по одному фото должно быть видно всё сразу: все ли хабы
// определились и опросили порты, видна ли флешка и читается ли она на самом деле (не
// только "нашлась", а прочитаны мегабайты с проверкой повтором и файлы раздела EFI), и
// что с сенсором. Чтение флешки идёт один раз вместе с первым отчётом о загрузке, хабы и
// сенсор считаются заново при каждом показе.
#include "panel.hpp"
#include "../drivers/xhci.hpp"
#include "../drivers/touch.hpp"
#include "../fs/mount.hpp"
#include "../lib/mutex.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../ui/core.hpp"
#include "../ui/wm.hpp"

namespace yvak::desk {
namespace {
constexpr u32 CHUNK = 128;              // секторов за раз: 64 КБ
constexpr u32 READ_SECTORS = 8192;      // 4 МБ с начала диска
constexpr int DISK_CAP = 1536;
constexpr int FILE_CAP = 16384;
constexpr u16 VID_CVT = 0x1ff7;

char g_disk[DISK_CAP];                  // итог чтения флешек, до проверки пусто
int g_diskVerdict = 0;                  // 0 не проверяли, 1 всё прочиталось, -1 ошибка, -2 флешки нет
int g_writeVerdict = 0;                 // 0 не писали, 1 записано и прочитано обратно, -1 нет

struct T {
    char* b; int cap; int n = 0;
    T(char* buf, int c) : b(buf), cap(c) { if (cap > 0) b[0] = 0; }
    T& s(const char* t) { while (t && *t && n < cap - 1) b[n++] = *t++; b[n] = 0; return *this; }
    T& u(u64 v) {
        char t[24]; int k = 0;
        do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (k && n < cap - 1) b[n++] = t[--k];
        b[n] = 0;
        return *this;
    }
    T& x(u32 v, int digits) {
        const char* h = "0123456789abcdef";
        for (int k = digits - 1; k >= 0 && n < cap - 1; --k) b[n++] = h[(v >> (k * 4)) & 15];
        b[n] = 0;
        return *this;
    }
};

u32 hash(const u8* p, u32 n) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < n; ++i) { h ^= p[i]; h *= 16777619u; }
    return h;
}

// Одна флешка: 4 МБ подряд, повтор первого куска (данные те же), последний сектор
// (адресация до конца диска), метка 55 AA в нулевом секторе. true - всё прошло.
bool testDisk(T& t, int i, u8* buf) {
    u64 blocks = xhci::usbDiskBlocks(i);
    t.s("  ").s(xhci::usbDiskVendor(i)).s(" ").s(xhci::usbDiskProduct(i)).s(", ").u(blocks / 2048).s(" МБ: ");
    if (blocks == 0) { t.s("ОШИБКА, размер 0\n"); return false; }
    u32 total = blocks < READ_SECTORS ? (u32)blocks : READ_SECTORS;
    u64 t0 = ui::wm::nowMs();
    u32 first = 0;
    bool sig = false;
    for (u32 lba = 0; lba < total; lba += CHUNK) {
        u32 n = total - lba < CHUNK ? total - lba : CHUNK;
        if (!xhci::usbDiskRead(i, lba, buf, n)) { t.s("ОШИБКА чтения, сектор ").u(lba).s("\n"); return false; }
        if (lba == 0) { first = hash(buf, n * 512); sig = buf[510] == 0x55 && buf[511] == 0xAA; }
    }
    u64 ms = ui::wm::nowMs() - t0;
    u32 n0 = total < CHUNK ? total : CHUNK;
    if (!xhci::usbDiskRead(i, 0, buf, n0)) { t.s("ОШИБКА повторного чтения\n"); return false; }
    if (hash(buf, n0 * 512) != first) { t.s("ОШИБКА: повтор прочитал другие данные\n"); return false; }
    if (!xhci::usbDiskRead(i, (u32)(blocks - 1), buf, 1)) { t.s("ОШИБКА: последний сектор не читается\n"); return false; }
    t.s("прочитано ").u((u64)total / 2048).s(" МБ");
    if (ms) t.s(" за ").u(ms).s(" мс (").u((u64)total * 512 / 1024 * 1000 / ms / 1024).s(" МБ/с)");
    t.s(", повтор совпал, конец диска читается");
    t.s(sig ? ", метка 55AA есть\n" : ", метки 55AA нет\n");
    return true;
}

void hubsPart(T& t, bool& ok) {
    int nh = xhci::hubCount(), ss = 0;
    for (int k = 0; k < nh; ++k) if (xhci::hubSs(k)) ++ss;
    t.s("Хабы: ").u((u64)nh).s(" (USB 3.0: ").u((u64)ss).s(", USB 2.0: ").u((u64)(nh - ss)).s(")\n");
    for (int k = 0; k < nh; ++k) {
        u16 hv = 0, hp = 0, live = 0; int rp = 0, tier = 0, np = 0; u32 rt = 0;
        if (!xhci::hubInfo(k, hv, hp, rp, rt, tier, np, live)) continue;
        int busy = 0;
        for (int q = 1; q <= np && q < 16; ++q) if (live & (1u << q)) ++busy;
        int dead = xhci::hubDeadPorts(k);
        t.s("  ").x(hv, 4).s(":").x(hp, 4).s(xhci::hubSs(k) ? " USB3" : " USB2").s(", корень ").u((u64)rp)
         .s(", уровень ").u((u64)tier).s(", портов ").u((u64)np).s(", занято ").u((u64)busy);
        if (dead) { t.s(", БЕЗ ОТВЕТА портов ").u((u64)dead); ok = false; }
        t.s("\n");
    }
    static char fails[2048];
    int nf = xhci::failures(fails, sizeof(fails));
    if (nf) { ok = false; t.s("Отказы USB: ").u((u64)nf).s("\n").s(fails); }
}

// Сенсор: тот, что не запасной интерфейс. 0 нет, 1 есть и шлёт отчёты, 2 есть, ждёт касания.
int sensorPart(T& t) {
    // Настоящий сенсор (с пальцами) важнее абсолютного указателя вроде usb-tablet.
    int found = -1;
    for (int k = 0; k < xhci::devices(); ++k) {
        if (xhci::deviceType(k) != 3 || xhci::devSecondary(k)) continue;
        int c = 0, pn = 0, rid = 0; bool absP = true;
        xhci::devTouchInfo(k, c, pn, rid, absP);
        if (found < 0 || !absP) found = k;
        if (!absP) break;
    }
    if (found < 0) {
        t.s(xhci::seenVendor(VID_CVT) ? "Сенсор: CVT виден на шине, но как сенсор НЕ заведён\n" : "Сенсор: не найден\n");
        return 0;
    }
    u16 v = 0, p = 0;
    xhci::devVidPid(found, v, p);
    int mode = xhci::devMode(found), reps = xhci::devReports(found);
    t.s("Сенсор ").x(v, 4).s(":").x(p, 4).s(", интерфейс ").u((u64)(xhci::devIfNum(found) < 0 ? 0 : xhci::devIfNum(found)));
    t.s(mode == 1 ? ", режим multitouch принят" : mode == 2 ? ", режим multitouch НЕ принят" : ", без режима");
    t.s(", отчётов ").u((u64)reps).s(", касаний ").u(touch::downs());
    t.s(reps ? "\n" : ". Коснитесь экрана.\n");
    return reps ? 1 : 2;
}
}

// Чтение всех флешек и раздела EFI загрузочной. Вызывается из отчёта о загрузке.
void selfTestDisks() {
    T t(g_disk, DISK_CAP);
    u8* buf = static_cast<u8*>(ui::allocBytes(CHUNK * 512));
    if (!buf) { t.s("  нет памяти под проверку\n"); g_diskVerdict = -1; return; }
    int seen = 0; bool ok = true;
    for (int i = 0; i < xhci::usbMaxDisks(); ++i) {
        if (!xhci::usbDiskAt(i)) continue;
        ++seen;
        if (!testDisk(t, i, buf)) ok = false;
    }
    ui::freeBytes(buf);
    char* f = static_cast<char*>(ui::allocBytes(FILE_CAP));
    int got = f ? mount::readBootEsp("EFI/BOOT/limine.conf", f, FILE_CAP) : -1;
    if (f) ui::freeBytes(f);
    if (got > 0) t.s("  раздел EFI загрузочной флешки читается: limine.conf ").u((u64)got).s(" байт\n");
    else { t.s("  раздел EFI загрузочной флешки НЕ прочитан\n"); if (seen) ok = false; }
    g_diskVerdict = !seen ? -2 : ok ? 1 : -1;
    klog::f("самопроверка: флешек %d, %s\n", seen, g_diskVerdict == 1 ? "читаются" : "есть ошибки");
}

// Отчёт о загрузке записан: читаем его обратно и сравниваем.
void selfTestWritten(const char* name, const char* data, u64 len) {
    if (!name) { g_writeVerdict = -1; return; }
    char* back = static_cast<char*>(ui::allocBytes(len + 16));
    if (!back) { g_writeVerdict = -1; return; }
    int got = mount::readBootEsp(name, back, (int)len + 16);
    g_writeVerdict = (got == (int)len && memcmp(back, data, len) == 0) ? 1 : -1;
    ui::freeBytes(back);
}

int selfTestText(char* buf, int cap) {
    static Mutex one;                    // зовут стол и поток отчёта
    MutexGuard guard(one);
    T t(buf, cap);
    static char body[6144];
    T b(body, sizeof(body));
    bool hubsOk = true;
    hubsPart(b, hubsOk);
    int sensor = sensorPart(b);
    b.s("Флешки:\n");
    if (g_diskVerdict == 0) b.s("  ещё не проверены (через 20 с после запуска)\n");
    else if (g_diskVerdict == -2) b.s("  НЕ ВИДНО ни одной\n");
    else b.s(g_disk);
    if (g_writeVerdict == 1) b.s("  отчёт записан на флешку и прочитан обратно без расхождений\n");
    else if (g_writeVerdict == -1) b.s("  отчёт на флешку НЕ записался или прочитался не так\n");

    t.s("САМОПРОВЕРКА: хабы ").s(hubsOk ? "OK" : "ОТКАЗ");
    t.s(", флешка ").s(g_diskVerdict == 1 && g_writeVerdict != -1 ? "OK" : g_diskVerdict == 0 ? "ждёт" :
                       g_diskVerdict == -2 ? "НЕ ВИДНА" : "ОШИБКА");
    t.s(", сенсор ").s(sensor == 1 ? "OK" : sensor == 2 ? "ждёт касания" : "НЕТ").s("\n");
    t.s(body);
    return t.n;
}
}
