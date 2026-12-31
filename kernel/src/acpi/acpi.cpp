// ЫвакОС - ACPI на uACPI (см. acpi.hpp).
//
// Порядок как велит uACPI: таблицы -> пространство имён -> обработчик EC (до _INI,
// иначе методы, читающие EC, падают) -> инициализация устройств -> GPE.
// Встроенный контроллер (EC) свой: uACPI его не несёт. Через EC Dell отдаёт заряд
// батареи, а события (крышка, кнопки, сеть) приходят его запросами _Qxx.
#include "acpi.hpp"
#include "glue.hpp"
#include <uacpi/uacpi.h>
#include <uacpi/event.h>
#include <uacpi/notify.h>
#include <uacpi/opregion.h>
#include <uacpi/resources.h>
#include <uacpi/sleep.h>
#include <uacpi/tables.h>
#include <uacpi/utilities.h>
#include <uacpi/acpi.h>
#include "../io.h"
#include "../power.hpp"
#include "../sched/sched.hpp"
#include "../cpu/pit.hpp"
#include "../lib/klog.hpp"
#include "../lib/mutex.hpp"
#include "../desk/desk.hpp"
#include "../fs/journal.hpp"
#include "../fs/ramfs.hpp"
#include "../version.hpp"
#include "../lib/string.h"

namespace yvak::acpi {
namespace {
constexpr u32 START_DELAY_MS = 3000;   // после старта стола, чтобы не тормозить загрузку
constexpr u32 POLL_MS = 20;            // SCI опросом
constexpr u32 BATTERY_EVERY_MS = 10000;

volatile bool g_ready = false;
bool g_off = false;
Battery g_bat;
Mutex g_batLock;
volatile int g_ac = -1, g_lid = -1;
volatile u32 g_lidGen = 0;
volatile bool g_refresh = false;       // Notify от батареи или сети: перечитать сразу
u8 g_hist[HISTORY_MAX];
int g_histHead = 0, g_histN = 0;

void recordHistory() {
    MutexGuard g(g_batLock);
    if (!g_bat.present || g_bat.percent < 0) return;
    g_hist[g_histHead] = (u8)(g_bat.percent | (g_bat.charging ? HISTORY_CHARGING : 0));
    g_histHead = (g_histHead + 1) % HISTORY_MAX;
    if (g_histN < HISTORY_MAX) ++g_histN;
}

constexpr int MAX_BATS = 4;
uacpi_namespace_node* g_batNodes[MAX_BATS] = {};
int g_bats = 0;
uacpi_namespace_node* g_acNode = nullptr;
uacpi_namespace_node* g_lidNode = nullptr;

u64 msNow() { u32 hz = pit::hz() ? pit::hz() : 100; return pit::ticks() * 1000 / hz; }

// ---------------- Встроенный контроллер ----------------
constexpr u8 EC_OBF = 0x01, EC_IBF = 0x02, EC_SCI_EVT = 0x20;
constexpr u8 EC_RD = 0x80, EC_WR = 0x81, EC_QR = 0x84;
constexpr int EC_WAIT_US = 20000;
u16 g_ecData = 0, g_ecCmd = 0;
int g_ecGpe = -1;
uacpi_namespace_node* g_ecNode = nullptr;
Mutex g_ecLock;

bool ecWait(u8 mask, bool set) {
    for (int i = 0; i < EC_WAIT_US; ++i) {
        if (((io::inb(g_ecCmd) & mask) != 0) == set) return true;
        io::inb(0x80);
    }
    return false;
}
bool ecRead(u8 addr, u8& v) {
    MutexGuard g(g_ecLock);
    if (!ecWait(EC_IBF, false)) return false;
    io::outb(g_ecCmd, EC_RD);
    if (!ecWait(EC_IBF, false)) return false;
    io::outb(g_ecData, addr);
    if (!ecWait(EC_OBF, true)) return false;
    v = io::inb(g_ecData);
    return true;
}
bool ecWrite(u8 addr, u8 v) {
    MutexGuard g(g_ecLock);
    if (!ecWait(EC_IBF, false)) return false;
    io::outb(g_ecCmd, EC_WR);
    if (!ecWait(EC_IBF, false)) return false;
    io::outb(g_ecData, addr);
    if (!ecWait(EC_IBF, false)) return false;
    io::outb(g_ecData, v);
    return ecWait(EC_IBF, false);
}
int ecQuery() {
    MutexGuard g(g_ecLock);
    if (!(io::inb(g_ecCmd) & EC_SCI_EVT)) return 0;
    if (!ecWait(EC_IBF, false)) return -1;
    io::outb(g_ecCmd, EC_QR);
    if (!ecWait(EC_OBF, true)) return -1;
    return io::inb(g_ecData);
}

uacpi_status ecRegion(uacpi_region_op op, uacpi_handle data) {
    if (op == UACPI_REGION_OP_ATTACH || op == UACPI_REGION_OP_DETACH) return UACPI_STATUS_OK;
    if (op != UACPI_REGION_OP_READ && op != UACPI_REGION_OP_WRITE) return UACPI_STATUS_INVALID_ARGUMENT;
    auto* rw = static_cast<uacpi_region_rw_data*>(data);
    u64 value = op == UACPI_REGION_OP_WRITE ? rw->value : 0;
    for (u8 i = 0; i < rw->byte_width; ++i) {
        u8 addr = (u8)(rw->offset + i);
        if (op == UACPI_REGION_OP_READ) {
            u8 b = 0;
            if (!ecRead(addr, b)) return UACPI_STATUS_HARDWARE_TIMEOUT;
            value |= (u64)b << (i * 8);
        } else if (!ecWrite(addr, (u8)(value >> (i * 8)))) {
            return UACPI_STATUS_HARDWARE_TIMEOUT;
        }
    }
    if (op == UACPI_REGION_OP_READ) rw->value = value;
    return UACPI_STATUS_OK;
}

// Событие EC: забираем номера, пока есть, и зовём методы _Qxx. GPE снова включаем,
// только когда очередь пуста, иначе EC держит линию и событие приходит снова.
void ecQueryWork(uacpi_handle) {
    for (int k = 0; k < 16; ++k) {
        int q = ecQuery();
        if (q <= 0) break;
        power::noteEcEvent(q);
        char name[5] = { '_', 'Q', "0123456789ABCDEF"[(q >> 4) & 0xF], "0123456789ABCDEF"[q & 0xF], 0 };
        static u8 s_seen[32] = {};
        if (!(s_seen[q >> 3] & (1u << (q & 7)))) {
            s_seen[q >> 3] |= (u8)(1u << (q & 7));
            klog::f("acpi: событие EC %s\n", name);
        }
        if (g_ecNode) uacpi_eval_simple(g_ecNode, name, nullptr);
    }
    uacpi_finish_handling_gpe(nullptr, (u16)g_ecGpe);
}

uacpi_interrupt_ret ecGpe(uacpi_handle, uacpi_namespace_node*, uacpi_u16) {
    uacpi_kernel_schedule_work(UACPI_WORK_GPE_EXECUTION, nullptr, ecQueryWork, nullptr);
    return UACPI_INTERRUPT_HANDLED;   // без REENABLE: включит ecQueryWork
}

uacpi_iteration_decision ecResource(void* user, uacpi_resource* r) {
    int& n = *static_cast<int*>(user);
    u16 port = 0;
    if (r->type == UACPI_RESOURCE_TYPE_IO) port = r->io.minimum;
    else if (r->type == UACPI_RESOURCE_TYPE_FIXED_IO) port = r->fixed_io.address;
    else return UACPI_ITERATION_DECISION_CONTINUE;
    if (n == 0) g_ecData = port; else if (n == 1) g_ecCmd = port;
    ++n;
    return n >= 2 ? UACPI_ITERATION_DECISION_BREAK : UACPI_ITERATION_DECISION_CONTINUE;
}

uacpi_iteration_decision ecDevice(void*, uacpi_namespace_node* node, uacpi_u32) {
    int n = 0;
    u16 d = g_ecData, c = g_ecCmd;
    uacpi_for_each_device_resource(node, "_CRS", ecResource, &n);
    if (n < 2) { g_ecData = d; g_ecCmd = c; return UACPI_ITERATION_DECISION_CONTINUE; }
    g_ecNode = node;
    u64 gpe = 0;
    if (uacpi_eval_simple_integer(node, "_GPE", &gpe) == UACPI_STATUS_OK) g_ecGpe = (int)gpe;
    return UACPI_ITERATION_DECISION_BREAK;
}

// Сначала ECDT (EC нужен ещё до разбора устройств), потом устройство PNP0C09.
void ecSetup() {
    uacpi_table t;
    if (uacpi_table_find_by_signature("ECDT", &t) == UACPI_STATUS_OK) {
        auto* e = reinterpret_cast<acpi_ecdt*>(t.hdr);
        g_ecCmd = (u16)e->ec_control.address;
        g_ecData = (u16)e->ec_data.address;
        g_ecGpe = e->gpe_bit;
        uacpi_namespace_node_find(nullptr, e->ec_id, &g_ecNode);
        uacpi_table_unref(&t);
    }
    if (!g_ecNode) uacpi_find_devices("PNP0C09", ecDevice, nullptr);
    if (!g_ecCmd || !g_ecData) { klog::f("acpi: встроенного контроллера нет\n"); return; }
    uacpi_status s = uacpi_install_address_space_handler(g_ecNode ? g_ecNode : uacpi_namespace_root(),
                                                         UACPI_ADDRESS_SPACE_EMBEDDED_CONTROLLER, ecRegion, nullptr);
    klog::f("acpi: EC порты %x/%x, GPE %d, обработчик %s\n", g_ecData, g_ecCmd, g_ecGpe,
            s == UACPI_STATUS_OK ? "стоит" : uacpi_status_to_string(s));
}

void ecEnableGpe() {
    if (g_ecGpe < 0) return;
    uacpi_status s = uacpi_install_gpe_handler(nullptr, (u16)g_ecGpe, UACPI_GPE_TRIGGERING_EDGE, ecGpe, nullptr);
    if (s != UACPI_STATUS_OK) klog::f("acpi: GPE EC не встал: %s\n", uacpi_status_to_string(s));
}

// ---------------- Устройства ----------------
uacpi_iteration_decision firstDevice(void* user, uacpi_namespace_node* node, uacpi_u32) {
    *static_cast<uacpi_namespace_node**>(user) = node;
    return UACPI_ITERATION_DECISION_BREAK;
}

uacpi_iteration_decision nextBattery(void*, uacpi_namespace_node* node, uacpi_u32) {
    if (g_bats < MAX_BATS) g_batNodes[g_bats++] = node;
    return UACPI_ITERATION_DECISION_CONTINUE;
}

u32 pkgInt(uacpi_object_array& a, u32 i) {
    u64 v = 0;
    if (i < a.count) uacpi_object_get_integer(a.objects[i], &v);
    return (u32)v;
}

constexpr u32 ACPI_UNKNOWN = 0xFFFFFFFF;

// _BIX (новый) или _BIF (старый): единицы, проектная и последняя полная ёмкость, модель.
void readBatteryInfo(uacpi_namespace_node* node, Battery& b) {
    uacpi_object* o = nullptr;
    bool bix = uacpi_eval_simple_package(node, "_BIX", &o) == UACPI_STATUS_OK;
    if (!bix && uacpi_eval_simple_package(node, "_BIF", &o) != UACPI_STATUS_OK) return;
    uacpi_object_array a{};
    if (uacpi_object_get_package(o, &a) == UACPI_STATUS_OK) {
        u32 base = bix ? 1 : 0;
        b.milliWatts = pkgInt(a, base) == 0;
        b.designCap = pkgInt(a, base + 1);
        b.fullCap = pkgInt(a, base + 2);
        u32 modelIdx = bix ? 16 : 9;
        uacpi_data_view v{};
        if (modelIdx < a.count && uacpi_object_get_string(a.objects[modelIdx], &v) == UACPI_STATUS_OK) {
            u32 n = 0;
            for (; n < v.length && n + 1 < sizeof b.model && v.text[n]; ++n) b.model[n] = v.text[n];
            b.model[n] = 0;
        }
    }
    uacpi_object_unref(o);
}

// Есть ли батарея в отсеке: это бит 4, а бит 0 говорит только про сам отсек. У ноутбуков Dell
// отсеков описано два, и пустой может стоять первым. Нет _STA - батарея на месте.
bool batteryIn(uacpi_namespace_node* n, u64* raw = nullptr) {
    u64 sta = 0x1F;
    if (uacpi_eval_simple_integer(n, "_STA", &sta) != UACPI_STATUS_OK) sta = 0x1F;
    if (raw) *raw = sta;
    return sta & 0x10;
}

void readState(uacpi_namespace_node* n, Battery& b) {
    uacpi_object* o = nullptr;
    if (uacpi_eval_simple_package(n, "_BST", &o) != UACPI_STATUS_OK) return;
    uacpi_object_array a{};
    if (uacpi_object_get_package(o, &a) == UACPI_STATUS_OK) {
        u32 st = pkgInt(a, 0);
        b.discharging = st & 1;
        b.charging = st & 2;
        b.critical = st & 4;
        b.rate = pkgInt(a, 1);
        b.remainCap = pkgInt(a, 2);
        b.voltage = pkgInt(a, 3);
    }
    uacpi_object_unref(o);
}

// Две батареи в одних единицах показываются как одна общая.
void join(Battery& b, const Battery& x) {
    auto known = [](u32 v) { return v && v != ACPI_UNKNOWN; };
    auto sum = [&](u32 p, u32 q) { return known(p) && known(q) ? p + q : known(p) ? p : q; };
    if (b.milliWatts != x.milliWatts) return;
    b.designCap = sum(b.designCap, x.designCap); b.fullCap = sum(b.fullCap, x.fullCap);
    b.remainCap = sum(b.remainCap, x.remainCap); b.rate = sum(b.rate, x.rate);
    b.discharging |= x.discharging; b.charging |= x.charging; b.critical &= x.critical;
}

// Один раз за запуск: ответы батареи как есть. По ним видно, пуст отсек, молчит контроллер
// или метод изготовителя вернул не то. Серийный номер не пишем.
void logRaw(uacpi_namespace_node* n, int bay) {
    static const struct { const char* method; u32 numbers; } ASK[] = { { "_BIX", 5 }, { "_BIF", 5 }, { "_BST", 4 } };
    for (const auto& q : ASK) {
        uacpi_object* o = nullptr;
        uacpi_status s = uacpi_eval_simple_package(n, q.method, &o);
        uacpi_object_array a{};
        if (s != UACPI_STATUS_OK || uacpi_object_get_package(o, &a) != UACPI_STATUS_OK)
            klog::f("acpi: отсек %d %s: %s\n", bay, q.method, uacpi_status_to_string(s));
        else
            klog::f("acpi: отсек %d %s: полей %u: %x %x %x %x %x\n", bay, q.method, (unsigned)a.count, pkgInt(a, 0), pkgInt(a, 1),
                    pkgInt(a, 2), pkgInt(a, 3), q.numbers > 4 ? pkgInt(a, 4) : 0);
        if (o) uacpi_object_unref(o);
    }
}

// Таблицы ACPI этого компьютера рядом с журналом: без них чужой AML не разобрать.
void saveTables() {
    if (!journal::active()) return;
    static constexpr const char* KINDS[] = { "DSDT", "SSDT" };
    for (const char* sig : KINDS) {
        uacpi_table t;
        if (uacpi_table_find_by_signature(sig, &t) != UACPI_STATUS_OK) continue;
        for (int i = 0; i < 16; ++i) {
            const u32 n = t.hdr->length;
            char path[96];
            static constexpr char FOLDER[] = "/home/.journal/acpi-";
            memcpy(path, FOLDER, sizeof FOLDER);
            char* p = path + sizeof FOLDER - 1;
            memcpy(p, sig, 4); p += 4;
            *p++ = '-';
            // Размер и сумма в имени: флешка ходит по разным компьютерам, таблицы у них свои.
            for (u32 v = n << 8 | t.hdr->checksum, k = 0; k < 8; ++k) *p++ = "0123456789abcdef"[v >> (28 - 4 * k) & 15];
            memcpy(p, ".aml", 5);
            if (n >= sizeof(acpi_sdt_hdr) && n <= 1u << 20 && !fs::resolve(path, nullptr)) fs::writePath(path, reinterpret_cast<const char*>(t.hdr), n);
            if (uacpi_table_find_next_with_same_signature(&t) != UACPI_STATUS_OK) break;
        }
    }
}

void readBattery() {
    Battery b;
    for (int i = 0; i < g_bats; ++i) {
        if (!batteryIn(g_batNodes[i])) continue;
        Battery x;
        x.present = true;
        readBatteryInfo(g_batNodes[i], x);
        readState(g_batNodes[i], x);
        if (b.present) join(b, x); else b = x;
    }
    u32 full = b.fullCap && b.fullCap != ACPI_UNKNOWN ? b.fullCap : b.designCap;
    if (b.present && full && full != ACPI_UNKNOWN && b.remainCap != ACPI_UNKNOWN) {
        u32 p = (u32)((u64)b.remainCap * 100 / full);
        b.percent = p > 100 ? 100 : (int)p;
    }
    if (b.discharging && b.rate && b.rate != ACPI_UNKNOWN && b.remainCap != ACPI_UNKNOWN)
        b.minutesLeft = (int)((u64)b.remainCap * 60 / b.rate);
    if (g_acNode) {
        u64 psr = 0;
        if (uacpi_eval_simple_integer(g_acNode, "_PSR", &psr) == UACPI_STATUS_OK) g_ac = psr ? 1 : 0;
    }
    MutexGuard g(g_batLock);
    g_bat = b;
}

void readLid() {
    if (!g_lidNode) return;
    u64 v = 1;
    if (uacpi_eval_simple_integer(g_lidNode, "_LID", &v) != UACPI_STATUS_OK) return;
    int now = v ? 1 : 0;
    if (now != g_lid) {
        bool first = g_lid < 0;
        g_lid = now;
        ++g_lidGen;
        if (!first) klog::f("acpi: крышка %s\n", now ? "открыта" : "закрыта");
    }
}

uacpi_status onNotify(uacpi_handle ctx, uacpi_namespace_node*, uacpi_u64 value) {
    if (ctx == &g_lidNode) readLid();       // это и так рабочий поток uACPI
    else g_refresh = true;
    (void)value;
    return UACPI_STATUS_OK;
}

uacpi_interrupt_ret onPowerButton(uacpi_handle) {
    power::notePowerButton();
    return UACPI_INTERRUPT_HANDLED;
}

void findDevices() {
    uacpi_find_devices("PNP0C0A", nextBattery, nullptr);
    uacpi_find_devices("ACPI0003", firstDevice, &g_acNode);
    uacpi_find_devices("PNP0C0D", firstDevice, &g_lidNode);
    for (int i = 0; i < g_bats; ++i) uacpi_install_notify_handler(g_batNodes[i], onNotify, &g_bats);
    if (g_acNode) uacpi_install_notify_handler(g_acNode, onNotify, &g_acNode);
    if (g_lidNode) uacpi_install_notify_handler(g_lidNode, onNotify, &g_lidNode);
    for (int i = 0; i < g_bats; ++i) {
        u64 sta = 0;
        bool in = batteryIn(g_batNodes[i], &sta);
        klog::f("acpi: отсек батареи %d: _STA %x, %s\n", i, (unsigned)sta, in ? "батарея вставлена" : "пусто");
    }
    klog::f("acpi: отсеков батареи %d, сеть %s, крышка %s\n", g_bats, g_acNode ? "есть" : "нет", g_lidNode ? "есть" : "нет");
}

bool step(const char* what, uacpi_status s) {
    if (s == UACPI_STATUS_OK) return true;
    klog::f("acpi: %s не вышло: %s, остаюсь на старом опросе\n", what, uacpi_status_to_string(s));
    return false;
}

// Метка запуска на разделе данных. AML это программа изготовителя платы, и повесить она
// может всю машину. Пока идёт запуск, метка лежит в файле; осталась она с прошлого раза -
// значит, тогда мы зависли, и в этой версии системы ACPI больше не трогаем.
constexpr const char* PROBE = "/home/.journal/acpi-запуск.txt";
constexpr u32 SURVIVE_MS = 3000;       // столько надо прожить после запуска, чтобы снять метку

bool hungBefore() {
    fs::Node* f = fs::resolve(PROBE, nullptr);
    if (!f) return false;
    char was[64];
    i64 n = fs::readAt(f, 0, was, sizeof was - 1);
    was[n > 0 ? n : 0] = 0;
    return !strcmp(was, YVAK_VERSION);
}
void probeBegin() {
    if (journal::active()) fs::writePath(PROBE, YVAK_VERSION, strlen(YVAK_VERSION));
}
void probeEnd() {
    if (fs::Node* f = fs::resolve(PROBE, nullptr)) fs::remove(f);
}
// Строка обязана лежать на флешке раньше, чем начнётся шаг: иначе после зависания
// не узнать, на чём остановились.
void announce(const char* what) {
    klog::f("acpi: шаг: %s\n", what);
    journal::flush();
}

bool bringUp() {
    glue::start();
    announce("разбор таблиц");
    if (!step("разбор таблиц", uacpi_initialize(0))) return false;
    announce("загрузка AML");
    if (!step("загрузка AML", uacpi_namespace_load())) return false;
    // С этого места события ACPI разбирает uACPI, старый опрос power.cpp их бы отнимал.
    power::handOverEvents();
    ecSetup();
    announce("инициализация устройств");
    if (!step("инициализация устройств", uacpi_namespace_initialize())) return true;   // наполовину, но события наши
    ecEnableGpe();
    uacpi_install_fixed_event_handler(UACPI_FIXED_EVENT_POWER_BUTTON, onPowerButton, nullptr);
    findDevices();
    announce("включение событий");
    step("включение GPE", uacpi_finalize_gpe_initialization());
    announce("чтение батареи и крышки");
    return true;
}

// Событие, которое встаёт снова сразу после разбора, раз за разом. На M4800 так ведёт себя
// отсек привода: 50 раз в секунду, ядро занято, журнал пишет на флешку мегабайты. Глушим
// до перезагрузки. EC не трогаем: у него свои кнопки и батарея.
constexpr int GPES = 128, STORM_POLLS = 40;
constexpr u32 STORM_STEP_MS = 100;
void watchStorms(u64 now) {
    static u64 s_last = 0;
    static u8 s_run[GPES] = {};
    if (now - s_last < STORM_STEP_MS) return;
    s_last = now;
    for (int i = 0; i < GPES; ++i) {
        uacpi_event_info inf = (uacpi_event_info)0;
        if (i == g_ecGpe || uacpi_gpe_info(nullptr, (u16)i, &inf) != UACPI_STATUS_OK) { s_run[i] = 0; continue; }
        bool up = (inf & UACPI_EVENT_INFO_HW_STATUS) && (inf & UACPI_EVENT_INFO_ENABLED);
        s_run[i] = up ? (u8)(s_run[i] + 1) : 0;
        if (s_run[i] < STORM_POLLS) continue;
        s_run[i] = 0;
        uacpi_status s = uacpi_disable_gpe(nullptr, (u16)i);
        klog::f("acpi: событие GPE %d идёт без остановки, выключаю: %s\n", i, uacpi_status_to_string(s));
    }
}

[[noreturn]] void thread() {
    sched::nap(START_DELAY_MS);
    if (!desk::cfgInt("acpi.full", 1)) {
        klog::f("acpi: uACPI выключен настройкой acpi.full=0\n");
        for (;;) sched::nap(3600 * 1000);
    }
    if (hungBefore() && desk::cfgInt("acpi.full", 1) < 2) {
        klog::f("acpi: прошлый запуск завис на разборе ACPI, пропускаю (acpi.full=2 включит снова)\n");
        desk::notify("Питание", "Прошлый запуск завис на разборе ACPI этого компьютера. Теперь он пропущен: "
                     "заряд батареи и крышка не видны, остальное работает.", "battery");
        for (;;) sched::nap(3600 * 1000);
    }
    probeBegin();
    u64 t0 = msNow();
    bool up = bringUp();
    if (up) {
        readLid();
        readBattery();
        g_ready = true;
        for (int i = 0; i < g_bats; ++i) logRaw(g_batNodes[i], i);
        saveTables();
        Battery b; battery(b);
        klog::f("acpi: готово за %u мс; заряд %d%%, %s\n", (unsigned)(msNow() - t0), b.percent,
                g_ac == 1 ? "от сети" : g_ac == 0 ? "от батареи" : "питание неизвестно");
    }
    u64 lastBat = msNow(), lastHist = msNow();
    if (up) recordHistory();
    u64 started = msNow();
    bool probing = true;
    for (;;) {
        sched::nap(POLL_MS);
        if (probing && msNow() - started >= SURVIVE_MS) { probing = false; probeEnd(); }
        if (!up) continue;
        watchStorms(msNow());
        glue::pollIrq();
        u64 now = msNow();
        if (g_refresh || now - lastBat >= BATTERY_EVERY_MS) {
            g_refresh = false;
            lastBat = now;
            readBattery();
            readLid();   // на случай, если Notify от крышки не пришёл
        }
        if (now - lastHist >= HISTORY_STEP_SEC * 1000ull) { lastHist = now; recordHistory(); }
    }
}
}

void disable() { g_off = true; }
void start() {
    if (g_off) { klog::f("acpi: выключен строкой загрузчика\n"); return; }
    int t = sched::create(thread, 128 * 1024);
    if (t >= 0) sched::setName(t, "ACPI");
}
bool ready() { return g_ready; }
bool battery(Battery& out) {
    MutexGuard g(g_batLock);
    out = g_bat;
    return g_ready && g_bat.present;
}

namespace {
volatile int g_off5 = 0;                 // 0 не просили, 1 идёт, 2 готово, 3 плата отказала
volatile u8 g_typA = 0, g_typB = 0;
void offThread() {
    uacpi_object_array pkg;
    uacpi_object* obj = nullptr;
    uacpi_u64 a = 0, b = 0;
    bool ok = uacpi_eval_simple_package(nullptr, "\\_S5", &obj) == UACPI_STATUS_OK && uacpi_object_get_package(obj, &pkg) == UACPI_STATUS_OK
        && pkg.count >= 1 && uacpi_object_get_integer(pkg.objects[0], &a) == UACPI_STATUS_OK;
    if (ok) {
        // Второго числа у части плат нет, а бывает, что оба лежат в первом.
        if (pkg.count < 2 || uacpi_object_get_integer(pkg.objects[1], &b) != UACPI_STATUS_OK) b = a >> 8;
        g_typA = (u8)(a & 7); g_typB = (u8)(b & 7);
        const uacpi_status st = uacpi_prepare_for_sleep_state(UACPI_SLEEP_STATE_S5);
        if (st != UACPI_STATUS_OK) klog::f("acpi: подготовка к выключению: %s\n", uacpi_status_to_string(st));
        uacpi_disable_all_gpes();
    }
    g_off5 = ok ? 2 : 3;
    for (;;) sched::nap(1000);
}
}
bool prepareOff(u32 limitMs, u8& typA, u8& typB) {
    if (!g_ready || g_off5) return false;
    g_off5 = 1;
    const int t = sched::create(offThread, 64 * 1024);
    if (t < 0) return false;
    sched::setName(t, "Выключение");
    const u64 from = msNow();
    while (g_off5 == 1 && msNow() - from < limitMs) sched::nap(5);
    if (g_off5 != 2) return false;
    typA = g_typA; typB = g_typB;
    return true;
}

int acPower() { return g_ac; }
int batteryHistory(u8* out, int max) {
    MutexGuard g(g_batLock);
    int n = g_histN < max ? g_histN : max;
    int start = (g_histHead - n + HISTORY_MAX) % HISTORY_MAX;
    for (int i = 0; i < n; ++i) out[i] = g_hist[(start + i) % HISTORY_MAX];
    return n;
}
int lidOpen() { return g_lid; }
u32 lidGeneration() { return g_lidGen; }
}
