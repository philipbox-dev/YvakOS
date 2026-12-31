// ЫвакОС - драйвер xHCI (USB) + HID boot-протокол (клавиатура/мышь).

#include "xhci.hpp"
#include "../net/usbwifi.hpp"
#include "pci.hpp"
#include "keyboard.hpp"
#include "mouse.hpp"
#include "hidinput_kernel.hpp"
#include "hidtouch.hpp"
#include "touch.hpp"
#include "board.hpp"
#include "uac.hpp"
#include "uvc.hpp"
#include "camera.hpp"
#include "btusb.hpp"
#include "../net/bt/ath3k.hpp"
#include "../net/bt/service.hpp"
#include "../ui/core.hpp"
#include "cdcncm.hpp"
#include "../audio/audio.hpp"
#include "../audio/mic.hpp"
#include "../mem/pmm.hpp"
#include "../mem/vmm.hpp"
#include "../cpu/pit.hpp"
#include "../sched/sched.hpp"
#include "../lib/string.h"
#include "../lib/lock.hpp"
#include "../lib/klog.hpp"
#include "../net/net.hpp"

namespace yvak::xhci {
using namespace yvak;

namespace {
struct [[gnu::packed]] Trb { u64 param; u32 status; u32 control; };

constexpr int RING = 64;
constexpr int EVT_RING = 256;       // страница: камера даёт до 8 событий в миллисекунду

struct Ring { Trb* trb; u64 phys; int enq; u8 cycle; };

volatile u8* g_cap = nullptr;
volatile u8* g_op  = nullptr;
volatile u8* g_rt  = nullptr;
volatile u32* g_db = nullptr;
int g_ctxSize = 32;
int g_maxPorts = 0;
u64* g_dcbaa = nullptr;
bool g_portDone[256] = {};

Ring g_cmd;
Trb* g_evt = nullptr;
u64  g_evtPhys = 0;
int  g_evtDeq = 0;
u8   g_evtCcs = 1;

constexpr int MAXHC = 4;
struct Hc {
    volatile u8 *cap, *op, *rt; volatile u32* db;
    int ctxSize, maxPorts;
    u64* dcbaa;
    Ring cmd;
    Trb* evt; u64 evtPhys; int evtDeq; u8 evtCcs;
    bool portDone[256];
};
Hc g_hc[MAXHC];
int g_nhc = 0;
int g_curHc = 0;

volatile int g_stage = 0;
volatile int g_cfgTotal = 0;

bool g_enumError = false;
int  g_portTries[256];
volatile int g_reports = 0;
volatile int g_anyEvents = 0;
volatile u32 g_evType[64] = {};
volatile int g_lastCC = -1;
volatile int g_lastUnmatched = 0;
int g_ctrlCC = -1;              // код завершения последнего запроса по нулевой точке
inline void stageAt(int s) { if (s > g_stage) g_stage = s; }

void saveHc(int i) {
    Hc& h = g_hc[i];
    h.cap = g_cap; h.op = g_op; h.rt = g_rt; h.db = g_db;
    h.ctxSize = g_ctxSize; h.maxPorts = g_maxPorts; h.dcbaa = g_dcbaa;
    h.cmd = g_cmd; h.evt = g_evt; h.evtPhys = g_evtPhys; h.evtDeq = g_evtDeq; h.evtCcs = g_evtCcs;
    for (int p = 0; p < 256; ++p) h.portDone[p] = g_portDone[p];
}
void loadHc(int i) {
    Hc& h = g_hc[i];
    g_cap = h.cap; g_op = h.op; g_rt = h.rt; g_db = h.db;
    g_ctxSize = h.ctxSize; g_maxPorts = h.maxPorts; g_dcbaa = h.dcbaa;
    g_cmd = h.cmd; g_evt = h.evt; g_evtPhys = h.evtPhys; g_evtDeq = h.evtDeq; g_evtCcs = h.evtCcs;
    for (int p = 0; p < 256; ++p) g_portDone[p] = h.portDone[p];
    g_curHc = i;
}

char g_log[65536]; u32 g_logLen = 0;
void dputc(char c) {
    if (g_logLen >= sizeof(g_log) - 1) {
        // Срезаем начало по границе строки, чтобы первая строка не была обрубком.
        u32 cut = 8192;
        while (cut < g_logLen && g_log[cut - 1] != '\n') ++cut;
        for (u32 i = cut; i < g_logLen; ++i) g_log[i - cut] = g_log[i];
        g_logLen -= cut;
    }
    g_log[g_logLen++] = c; g_log[g_logLen] = 0;
}
void dputs(const char* s) { while (*s) dputc(*s++); }
void dnum(u64 v) { char b[21]; int i = 20; b[i--] = 0; if (!v) b[i--] = '0'; while (v) { b[i--] = '0' + v % 10; v /= 10; } dputs(&b[i + 1]); }
void dhex(u8 v) { const char* h = "0123456789ABCDEF"; dputc(h[v >> 4]); dputc(h[v & 0xF]); }

inline u32 rd(volatile u8* base, u64 off) { return *reinterpret_cast<volatile u32*>(base + off); }
inline void wr(volatile u8* base, u64 off, u32 v) { *reinterpret_cast<volatile u32*>(base + off) = v; }
inline void wr64(volatile u8* base, u64 off, u64 v) { *reinterpret_cast<volatile u64*>(base + off) = v; }

void msleep(u64 ms) {
    sched::nap((u32)ms);
}

// Ожидание флешки: прерываний контроллера у нас нет, ответ ловится опросом. Первые ~0,1 мс
// крутимся (быстрые ответы так не теряют в скорости), дальше спим по тику и проверяем снова:
// иначе всё время чтения ядро грелось на 100% впустую. Капиталисты пусть греют свои.
constexpr u32 SPIN_BEFORE_SLEEP = 6000;
bool mayNap();   // спать можно только потоку USB (загрузка и чужие потоки - опросом)
inline void waitStep(u32& spins) {
    if (spins < SPIN_BEFORE_SLEEP) { ++spins; asm volatile("pause"); return; }
    sched::nap(1);
}

// Контроллер может не уметь 64-битные адреса (бит AC64 в HCCPARAMS1), а на
// машине с большой памятью обычная страница запросто окажется выше 4 ГиБ.
// Тогда кольца и контексты лежат там, где контроллер их не видит: порт со
// связью есть, а устройство не перечисляется.
bool g_dma64 = false;

void* dma() {
    // Держим всё ниже 4 ГиБ независимо от AC64: так ведут себя и чужие
    // драйверы, а разницы в скорости тут нет.
    u64 p = pmm::allocBelow(0x100000000ull);
    if (!p) p = pmm::alloc();
    void* v = pmm::phys2virt(p);
    memset(v, 0, 4096);
    return v;
}
u64 virt2phys(void* v) { return reinterpret_cast<u64>(v) - pmm::hhdm(); }

void ringInit(Ring& r) {
    void* v = dma();
    r.trb = reinterpret_cast<Trb*>(v);
    r.phys = virt2phys(v);
    r.enq = 0; r.cycle = 1;
    r.trb[RING - 1].param = r.phys;
    r.trb[RING - 1].control = (6u << 10) | (1u << 1);
}

u64 ringPush(Ring& r, u64 param, u32 status, u32 control) {
    Trb* t = &r.trb[r.enq];
    u64 phys = r.phys + (u64)r.enq * sizeof(Trb);
    t->param = param; t->status = status;
    t->control = (control & ~1u) | r.cycle;
    if (++r.enq == RING - 1) {
        // Звено посреди цепочки TRB само должно нести флаг цепочки, иначе TD рвётся на нём.
        r.trb[RING - 1].control = (6u << 10) | (1u << 1) | r.cycle | (control & (1u << 4));
        r.enq = 0; r.cycle ^= 1;
    }
    return phys;
}

void handleXfer(int c, const Trb& ev, int cc);

int waitEvent(Trb* out, u64 timeoutMs, int wantType, u64 wantTrb = 0) {
    u64 hz = pit::hz() ? pit::hz() : 100, t0 = pit::ticks(), lim = (timeoutMs * hz) / 1000 + 1;
    u32 spins = 0;
    for (;;) {
        Trb* e = &g_evt[g_evtDeq];
        if ((e->control & 1) == g_evtCcs) {
            Trb cur = *e;
            g_anyEvents = g_anyEvents + 1;
            if (++g_evtDeq == EVT_RING) { g_evtDeq = 0; g_evtCcs ^= 1; }
            wr64(g_rt, 0x20 + 0x18, (g_evtPhys + (u64)g_evtDeq * sizeof(Trb)) | (1u << 3));
            int type = (cur.control >> 10) & 0x3F;
            g_evType[type & 63] = g_evType[type & 63] + 1;
            int cc = (cur.status >> 24) & 0xFF;
            if ((wantType == 0 || type == wantType) && (!wantTrb || cur.param == wantTrb)) {
                *out = cur; return cc;
            }
            if (type == 32) handleXfer(g_curHc, cur, cc);
            continue;
        }
        if (pit::ticks() - t0 > lim) return 0;
        if (spins < SPIN_BEFORE_SLEEP || !mayNap()) { ++spins; asm volatile("pause"); }
        else sched::nap(1);
    }
}

void biosHandoff() {
    u32 hcc1 = rd(g_cap, 0x10);
    u64 off = (u64)((hcc1 >> 16) & 0xFFFF) * 4;
    while (off) {
        u32 cap = rd(g_cap, off);
        if ((cap & 0xFF) == 1) {
            wr(g_cap, off, cap | (1u << 24));
            for (int i = 0; i < 200; ++i) {
                if (!(rd(g_cap, off) & (1u << 16))) break;
                msleep(2);
            }
            wr(g_cap, off + 4, 0);
            break;
        }
        u8 next = (cap >> 8) & 0xFF;
        if (!next) break;
        off += (u64)next * 4;
    }
}

void ringDoorbell(u32 slot, u32 target) { g_db[slot] = target; }

struct Dev {
    bool used = false;
    int slot = 0;
    int type = 0;
    int ifNum = 0;
    u8 ledsSent = 0xFF;
    int epDci = 0;
    Ring epRing;
    Ring intRing;
    u8* report = nullptr;
    u64 reportPhys = 0;
    int reportLen = 8;
    u8* devctx = nullptr;
    u8* inctx = nullptr;
    u8* ctrlbuf = nullptr;
    u64 ctrlPhys = 0;
    int resetTries = 0;
    int hc = 0;
    int rootPort = 0;
    bool input = false;
    int reportCount = 0;
    u8 usbKeyPrevious[8] = {};

    hidinput::Map in;           // клавиши, мышь и мультимедиа по описанию отчётов
    bool byMap = false;         // отчёты разбирать по нему, а не как загрузочные
    u8 media[keyboard::USB_MEDIA] = {};

    // Сенсорный экран или абсолютный указатель (type 3): раскладка отчёта и главный палец.
    hidtouch::Layout touch;
    int primaryId = -1;
    bool primaryDown = false;
    u16 lastX = 0, lastY = 0;
    // Все касания для потока touch::Contact: какие номера сейчас на экране.
    u8 liveId[hidtouch::MAX_CONTACTS] = {};
    u16 liveX[hidtouch::MAX_CONTACTS] = {}, liveY[hidtouch::MAX_CONTACTS] = {};
    int nlive = 0;
    // Второй и следующие HID-интерфейсы того же устройства: свой эндпойнт и кольцо,
    // а слот, контексты и нулевая точка общие с основной записью.
    bool secondary = false;
    u64 lastReportTick = 0;
    u32 route = 0;              // строка маршрута через хабы, 0 у корневого порта
    u16 vid = 0, pid = 0;
    int mode = 0;               // режим multitouch: 0 не нужен, 1 включён, 2 панель не приняла
    u32 idsSeen[8] = {};        // какие номера отчётов (первый байт) приходили
    u32 srcCount[5] = {};       // сенсор: сколько отчётов дал каждый путь (hidtouch::Source)
    u64 lastFingerTick = 0;     // когда последний раз пришли настоящие пальцы
    int framePending = 0;       // сенсор: сколько касаний кадра ещё в следующих отчётах
    u32 errCount = 0;           // отчёты с ошибкой (babble, STALL...) и код последней
    int errCC = 0;
    int lastGot = 0;            // длина последнего отчёта
};
constexpr int MAX_DEV = 24;     // с запасными HID-интерфейсами рамки и всем, что висит на хабах
Dev g_dev[MAX_DEV];
int g_ndev = 0;

// Хабы живут дольше одного обхода: их порты опрашиваются и потом, чтобы увидеть
// устройство, которое включилось позже (сенсор внутри Android-платы панели) или
// переподключилось.
constexpr int HUB_PORT_GIVE_UP = 6;
constexpr int MAX_HUB = 12;     // у Мостеха 4 хаба USB 3.0 и столько же их половин USB 2.0
struct Hub {
    bool used = false;
    Dev dev;                    // слот хаба, нулевая точка, буфер
    int hc = 0, rootPort = 0, tier = 0, nports = 0;
    u32 route = 0, speed = 0;
    bool ss = false;            // хаб USB 3.0 (SuperSpeed)
    u16 live = 0;               // на каких портах устройство уже заведено
    u8 tries[16] = {};
    // Отказы за всё время, отключение их не обнуляет. На Мостехе за хабом VIA сидит
    // "билборд" 2109:8817: на запрос молчит, через секунду переподключается, и так по
    // кругу. Каждый круг - секунда таймаута в потоке USB, а он же кормит звук и сенсор.
    u8 fails[16] = {};
    u8 statusFails[16] = {};    // сколько раз уже писали в журнал про отказ статуса
    // Хаб молчит: следующий опрос откладываем всё дальше. Флешку обслуживает тот же поток,
    // и полсекунды таймаута на каждый порт каждую секунду не оставляли ей времени.
    u64 quietUntil = 0;
    u8 failStreak = 0;
};
Hub g_hub[MAX_HUB];


// Сводка USB: каждое устройство одной строкой (где висит, что за класс, что с ним
// сделали, чем кончилось). Журнал на панели длинный, а по фото одной страницы надо
// понять, дошли ли до флешки и что решили про сенсор.
constexpr int MAX_SUM = 40;
struct SumRow {
    bool used = false;
    u8 hc = 0, rootPort = 0, tier = 0, speed = 0;
    u32 route = 0;
    u16 vid = 0, pid = 0;
    char cls[40] = {};
    char what[128] = {};
};
SumRow g_sum[MAX_SUM];
int g_curSum = -1;

// Сколько байт строки влезает в room целыми символами UTF-8: обрубок русской буквы в
// конце строки делал весь файл журнала "не UTF-8", и Редактор открывал его как KOI8-R.
int utf8Fit(const char* src, int room) {
    int n = 0;
    while (src[n]) {
        u8 c = (u8)src[n];
        int len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        if (n + len > room) break;
        n += len;
    }
    return n;
}

void scopy(char* dst, int cap, const char* src) {
    int n = src ? utf8Fit(src, cap - 1) : 0;
    for (int i = 0; i < n; ++i) dst[i] = src[i];
    dst[n] = 0;
}

// Строка о новом устройстве. Повторное подключение на том же месте пишется поверх.
int sumBegin(int rootPort, u32 route, int tier, u32 speed) {
    int idx = -1;
    for (int i = 0; i < MAX_SUM; ++i)
        if (g_sum[i].used && g_sum[i].hc == g_curHc && g_sum[i].rootPort == rootPort && g_sum[i].route == route) { idx = i; break; }
    if (idx < 0) for (int i = 0; i < MAX_SUM; ++i) if (!g_sum[i].used) { idx = i; break; }
    if (idx < 0) {
        for (int i = 1; i < MAX_SUM; ++i) g_sum[i - 1] = g_sum[i];
        idx = MAX_SUM - 1;
    }
    g_sum[idx] = SumRow{};
    SumRow& r = g_sum[idx];
    r.used = true; r.hc = (u8)g_curHc; r.rootPort = (u8)rootPort; r.tier = (u8)tier; r.speed = (u8)speed; r.route = route;
    scopy(r.what, sizeof(r.what), "перебор не закончен");
    g_curSum = idx;
    return idx;
}

void sumSet(const char* what) {
    if (g_curSum < 0 || g_curSum >= MAX_SUM) return;
    char* w = g_sum[g_curSum].what;
    while (*what == ' ') ++what;
    scopy(w, (int)sizeof(g_sum[0].what), what);
    for (int n = 0; w[n]; ++n) if (w[n] == '\n') { w[n] = 0; break; }
}

// Строка и в журнал, и в сводку.
void note(const char* text) { dputs(text); sumSet(text); }

// Строка без snprintf: в ядре его нет.
struct Line {
    char b[160];
    int n = 0;
    Line() { b[0] = 0; }
    Line& s(const char* t) { int k = t ? utf8Fit(t, 159 - n) : 0; while (k-- > 0) b[n++] = *t++; b[n] = 0; return *this; }
    Line& u(u64 v) {
        char t[24]; int k = 0;
        do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (k && n < 159) b[n++] = t[--k];
        b[n] = 0;
        return *this;
    }
    Line& x(u32 v, int digits) {
        const char* h = "0123456789abcdef";
        for (int k = digits - 1; k >= 0 && n < 159; --k) b[n++] = h[(v >> (k * 4)) & 15];
        b[n] = 0;
        return *this;
    }
};

const char* className(u8 cls) {
    switch (cls) {
        case 0x01: return "звук";
        case 0x02: return "CDC";
        case 0x03: return "HID";
        case 0x06: return "фото";
        case 0x07: return "принтер";
        case 0x08: return "диск";
        case 0x09: return "хаб";
        case 0x0A: return "CDC-данные";
        case 0x0B: return "карта";
        case 0x0E: return "видео";
        case 0x11: return "Billboard";
        case 0xE0: return "радио";
        case 0xEF: return "разное";
        case 0xFF: return "вендор";
        default: return "?";
    }
}

void sumClass(u8 cls) {
    if (g_curSum < 0) return;
    char* c = g_sum[g_curSum].cls;
    int n = 0; while (c[n]) ++n;
    const char* name = className(cls);
    // Хаб пишет класс и в устройстве, и в интерфейсе: второй раз не повторяем.
    int last = n; while (last > 0 && c[last - 1] != ',') --last;
    if (n && strcmp(c + last, name) == 0) return;
    int need = 1; for (const char* t = name; *t; ++t) ++need;
    if (n + need >= (int)sizeof(g_sum[0].cls)) return;
    if (n) c[n++] = ',';
    while (*name) c[n++] = *name++;
    c[n] = 0;
}

// Запрос по нулевой точке не прошёл: причина и код в журнал и в сводку.
void ctrlFail(const char* what);
void sumFail(const char* what) {
    ctrlFail(what);
    if (g_curSum < 0) return;
    char t[128]; int n = 0;
    auto put = [&](const char* x) { int k = utf8Fit(x, 126 - n); while (k-- > 0) t[n++] = *x++; };
    put("ОТКАЗ: "); put(what); put(", код ");
    char d[12]; int k = 0; int v = g_ctrlCC < 0 ? 0 : g_ctrlCC;
    do { d[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (k && n < 126) t[n++] = d[--k];
    t[n] = 0;
    sumSet(t);
}

constexpr int MAX_MSC = 4;
// Секторов за одну команду. Было 64 (32 КБ), и на флешке USB 3.0 выходил 1 МБ/с: каждую
// команду (CBW, данные, CSW) ещё надо дождаться в очереди нулевого ядра. Как у Linux:
// для SuperSpeed 1 МБ, для остальных 120 КБ, старые флешки больше не переваривают.
constexpr u32 MSC_MAX_CHUNK = 2048, MSC_CHUNK_USB2 = 240;
struct Msc {
    bool present = false;
    bool announced = false;
    int  hc = 0, slot = 0;
    int  rootPort = 0;
    u32  route = 0;             // через какие хабы: чтобы убрать флешку, вынутую из хаба
    int  inDci = 0, outDci = 0;
    int  ifNum = 0;
    u8   inEp = 0, outEp = 0;
    Ring inRing, outRing;
    u8*  data = nullptr;  u64 dataPhys = 0;
    u8*  cbw  = nullptr;  u64 cbwPhys  = 0;
    u8*  csw  = nullptr;  u64 cswPhys  = 0;
    u32  tag = 1;
    u32  chunk = MSC_CHUNK_USB2, mps = 512;
    u64  blocks = 0; u32 blockSize = 512;
    char vendor[9] = {}, product[17] = {};
    u32  gen = 0;
};
Msc g_msc[MAX_MSC];

constexpr int NETQ = 64;
struct NetFrame { u16 len; u8 data[1600]; };
struct UsbNet {
    bool present = false;
    int  kind = 0;
    int  hc = 0, slot = 0, rootPort = 0;
    u32  route = 0;             // путь через хабы, 0 - прямо в корневом порту
    int  inDci = 0, outDci = 0;
    u16  inMps = 512, outMps = 512;
    int  ctlIf = 0, dataIf = 0;
    Ring inRing, outRing;

    u8*  rxBuf = nullptr; u64 rxPhys = 0;
    u8*  txBuf = nullptr; u64 txPhys = 0;
    u64  rxTrb[8] = {}; bool rxPosted[8] = {};
    u32  reqId = 1;
    net::Netif nif;
    Lock qlock;
    NetFrame rxq[NETQ]; int rxHead = 0, rxCount = 0;
    NetFrame txq[NETQ]; int txHead = 0, txCount = 0;
};
UsbNet g_unet;
UsbNet g_uwifi;
Dev g_wifiDev;
const net::usbwifi::Driver* g_wifiDrv = nullptr;
Dev g_netDev;
constexpr u32 NET_RXBUF = 16384;
constexpr int NET_RXN = 8;
void netRxDone(UsbNet& u, const Trb& ev, int cc);
Dev g_mscDev[MAX_MSC];
u32 g_mscGen = 1;

bool g_inited = false;
int  g_ownerTid = -1;

volatile int  g_reqState = 0;
volatile int  g_reqDev = 0;
volatile u32  g_reqLba = 0;
volatile u32  g_reqCount = 0;
volatile int  g_reqWrite = 0;
volatile int  g_reqLock = 0;
volatile int  g_reqTid = -1;          // кто ждёт ответа: его будим, когда запрос выполнен
u8*           g_reqBuf = nullptr;

bool mayNap() { return g_ownerTid >= 0 && sched::current() == g_ownerTid; }

inline int xchg(volatile int* p, int v) { asm volatile("xchg %0,%1" : "+r"(v), "+m"(*p)); return v; }

void setupMsc(Dev& d, int rootPort, u32 route, int parentSlot, int parentPort, u32 speed,
              int bulkIn, int bulkInMps, int bulkOut, int bulkOutMps, int ifNum);
struct NetDesc { int kind, ctlIf, dataIf, dataAlt, in, inMps, out, outMps, macStr, cfgValue; const net::usbwifi::Driver* wifi; };
void setupNet(Dev& d, int rootPort, u32 route, int parentSlot, int parentPort, u32 speed, const NetDesc& nd);
void setupAudio(Dev& d, int rootPort, u32 route, int parentSlot, int parentPort, u32 speed,
                const uac::Desc& ua, int cfgValue, int nameIdx);
bool uaEvent(int c, const Trb& ev, int cc);
void uaDrop(int port);
// Микрофон (запись UAC1). shared - тот же слот, что и вывод звука (гарнитура).
void setupMic(Dev& d, int rootPort, u32 route, int parentSlot, int parentPort, u32 speed,
              const uac::Desc& ua, int cfgValue, int nameIdx, bool shared);
bool micEvent(int c, const Trb& ev, int cc);
void micDrop(int port);
Dev& uaDevRef();
bool uaPresent();
bool uaOnPort(int hc, int port);
// Камеры (xhci_cam.inc).
bool setupCam(Dev& d, int rootPort, u32 route, int parentSlot, int parentPort, u32 speed, const uvc::Desc& desc, int cfgValue, int nameIdx);
bool camEvent(int c, const Trb& ev, int cc);
void camDrop(int port);
void serviceCam();
// Bluetooth (xhci_bt.inc).
void setupBt(Dev& d, int rootPort, u32 route, int parentSlot, int parentPort, u32 speed, const btusb::Desc& desc, u16 rev);
bool btEvent(int c, const Trb& ev, int cc);
void btDrop(int port);
void btBehind(int hc, int rootPort, u32 route, u32 mask);
void serviceBt();
bool btPresent();
bool camAny();
bool micPresent();
Dev& camDev(int slot);

void ep0Reset(Dev& d);
void freePage(void* v);

// Описания отчётов HID, как их отдало устройство: для отчёта о загрузке (bootreport).
constexpr int MAX_HIDDESC = 6, HIDDESC_CAP = 2048;
struct HidDesc { u16 vid, pid; u8 ifNo; u16 len; u8 data[HIDDESC_CAP]; };
HidDesc g_hidDesc[MAX_HIDDESC];
int g_nHidDesc = 0;
u16 g_lastVid = 0, g_lastPid = 0;
void saveHidDesc(int ifNo, const u8* d, int len) {
    for (int i = 0; i < g_nHidDesc; ++i)
        if (g_hidDesc[i].vid == g_lastVid && g_hidDesc[i].pid == g_lastPid && g_hidDesc[i].ifNo == ifNo) return;
    if (g_nHidDesc >= MAX_HIDDESC) return;
    HidDesc& h = g_hidDesc[g_nHidDesc++];
    h.vid = g_lastVid; h.pid = g_lastPid; h.ifNo = (u8)ifNo;
    h.len = (u16)(len < HIDDESC_CAP ? len : HIDDESC_CAP);
    memcpy(h.data, d, h.len);
}

bool controlRaw(Dev& d, u8 rt_, u8 req, u16 val, u16 idx, u16 len, bool in, u64 dataPhys);
// Запрос по нулевой точке. На отказ (STALL) контроллер её останавливает, и без сброса
// все следующие запросы молча не проходят: так на рамке Irbis после отвергнутого
// SET_PROTOCOL не прошло включение режима multitouch, и сенсор молчал.
bool control(Dev& d, u8 rt_, u8 req, u16 val, u16 idx, u16 len, bool in, u64 dataPhys = 0) {
    if (controlRaw(d, rt_, req, val, idx, len, in, dataPhys)) return true;
    ep0Reset(d);
    return false;
}

bool controlRaw(Dev& d, u8 rt_, u8 req, u16 val, u16 idx, u16 len, bool in, u64 dataPhys) {
    u8 setup[8] = { rt_, req, (u8)val, (u8)(val >> 8), (u8)idx, (u8)(idx >> 8), (u8)len, (u8)(len >> 8) };
    u64 sp; memcpy(&sp, setup, 8);
    u32 trt = len ? (in ? 3u : 2u) : 0u;
    ringPush(d.epRing, sp, 8, (2u << 10) | (1u << 6) | (trt << 16));
    if (len) ringPush(d.epRing, dataPhys ? dataPhys : d.ctrlPhys, len, (3u << 10) | (in ? (1u << 16) : 0));
    u64 stTrb = ringPush(d.epRing, 0, 0, (4u << 10) | (((len && in) ? 0u : 1u) << 16) | (1u << 5));
    ringDoorbell(d.slot, 1);
    Trb ev;
    int cc = waitEvent(&ev, 500, 32, stTrb);
    g_ctrlCC = cc;
    return cc == 1;
}

// Код завершения xHCI словами: по журналу с панели надо сразу видеть, что случилось.
const char* ccName(int cc) {
    switch (cc) {
        case 0: return "нет ответа (таймаут)";
        case 1: return "успех";
        case 3: return "babble (пакет длиннее буфера)";
        case 4: return "ошибка передачи";
        case 5: return "ошибка TRB";
        case 6: return "STALL (устройство отказало)";
        case 11: return "слот не включён";
        case 12: return "точка не включена";
        case 13: return "короткий пакет";
        case 17: return "ошибка параметров контекста";
        case 19: return "ошибка контекста";
        case 21: return "ошибка доступа к памяти";
        default: return "?";
    }
}

// Запрос не прошёл: строка с причиной и кодом в журнал xHCI и в dmesg.
void ctrlFail(const char* what) {
    dputs("  ОТКАЗ: "); dputs(what); dputs(", код "); dnum((u64)g_ctrlCC);
    dputs(" ("); dputs(ccName(g_ctrlCC)); dputs(")\n");
    klog::f("usb: отказ: %s, код %d (%s)\n", what, g_ctrlCC, ccName(g_ctrlCC));
}

void ep0Reset(Dev& d) {
    if (!d.slot) return;
    Trb ev;
    ringPush(g_cmd, 0, 0, (14u << 10) | (1u << 16) | ((u32)d.slot << 24));
    ringDoorbell(0, 0);
    waitEvent(&ev, 200, 33);
    u64 deq = d.epRing.phys + (u64)d.epRing.enq * sizeof(Trb);
    ringPush(g_cmd, deq | d.epRing.cycle, 0, (16u << 10) | (1u << 16) | ((u32)d.slot << 24));
    ringDoorbell(0, 0);
    waitEvent(&ev, 200, 33);
}

u32 portSpeedToMps(u32 speed) {
    switch (speed) { case 1: return 8; case 2: return 8; case 3: return 64; default: return speed >= 4 ? 512 : 64; }
}

// Поток всех касаний (touch::Contact). Касание, пропавшее из кадра, где описаны все
// пальцы сразу, считаем поднятым, как и для главного пальца ниже.
void contactsReport(Dev& d, const hidtouch::Point* pts, int n, int frameCount) {
    if (!touch::contactsWanted()) return;
    u8 dev = (u8)(&d - g_dev);
    bool full = d.touch.contacts > 1 && frameCount >= 1 && frameCount <= d.touch.contacts;
    if (full) {
        for (int k = 0; k < d.nlive; ) {
            bool seen = false;
            for (int j = 0; j < n; ++j) if ((u8)pts[j].id == d.liveId[k]) seen = true;
            if (seen) { ++k; continue; }
            touch::Contact c; c.dev = dev; c.id = d.liveId[k]; c.down = false; c.x = d.liveX[k]; c.y = d.liveY[k];
            touch::pushContact(c);
            d.liveId[k] = d.liveId[d.nlive - 1]; d.liveX[k] = d.liveX[d.nlive - 1]; d.liveY[k] = d.liveY[d.nlive - 1];
            --d.nlive;
        }
    }
    for (int j = 0; j < n; ++j) {
        const hidtouch::Point& p = pts[j];
        u8 id = (u8)p.id;
        int k = 0;
        while (k < d.nlive && d.liveId[k] != id) ++k;
        if (!p.down && k == d.nlive) continue;        // отпускание незнакомого касания
        touch::Contact c; c.dev = dev; c.id = id; c.down = p.down; c.x = p.x; c.y = p.y;
        touch::pushContact(c);
        if (p.down) {
            if (k == d.nlive && d.nlive < hidtouch::MAX_CONTACTS) { d.liveId[k] = id; ++d.nlive; }
            if (k < d.nlive) { d.liveX[k] = p.x; d.liveY[k] = p.y; }
        } else {
            d.liveId[k] = d.liveId[d.nlive - 1]; d.liveX[k] = d.liveX[d.nlive - 1]; d.liveY[k] = d.liveY[d.nlive - 1];
            --d.nlive;
        }
    }
}

// Отчёт сенсора: из всех пальцев ведём один, первый коснувшийся. Остальные пока не нужны:
// жесты двумя пальцами - следующий этап.
void touchReport(Dev& d, const u8* r, int len) {
    hidtouch::Point pts[hidtouch::MAX_CONTACTS];
    int buttons = 0, wheel = 0, frameCount = -1, src = 0;
    int n = hidtouch::decode(d.touch, r, len, pts, hidtouch::MAX_CONTACTS, &buttons, &wheel, &frameCount, &src, &d.framePending);
    if (src >= 0 && src < 5) ++d.srcCount[src];
    if (n <= 0) return;
    // Мышь сенсора дублирует те же касания, если плата шлёт и то и другое: пока идут
    // настоящие пальцы, её не слушаем.
    u64 hz = pit::hz() ? pit::hz() : 100;
    if (src == hidtouch::SRC_MAIN || src == hidtouch::SRC_EXTRA || src == hidtouch::SRC_PEN) d.lastFingerTick = pit::ticks();
    else if (src == hidtouch::SRC_PTR && d.lastFingerTick && pit::ticks() - d.lastFingerTick < hz / 2) return;
    if (d.touch.absPointer) {
        touch::Event e;
        e.pointer = true; e.down = buttons & 1; e.buttons = (u8)buttons;
        e.wheel = (i8)(wheel < -127 ? -127 : wheel > 127 ? 127 : wheel);
        e.x = pts[0].x; e.y = pts[0].y;
        touch::push(e);
        return;
    }
    // Палец пропал из отчёта, где описаны все касания сразу: значит, его подняли, а
    // отдельного отчёта с отпусканием рамка не прислала. Иначе нажатие залипло бы.
    // В гибридном режиме кадр идёт несколькими отчётами (число касаний только в первом),
    // там пропажа пальца ничего не значит: проверяем только кадры, влезшие в один отчёт.
    contactsReport(d, pts, n, frameCount);
    if (d.primaryDown && d.touch.contacts > 1 && frameCount >= 1 && frameCount <= d.touch.contacts) {
        bool seen = false;
        for (int k = 0; k < n; ++k) if (pts[k].id == d.primaryId) seen = true;
        if (!seen) {
            touch::Event up;
            up.down = false; up.x = d.lastX; up.y = d.lastY;
            touch::push(up);
            d.primaryDown = false; d.primaryId = -1;
        }
    }
    for (int k = 0; k < n; ++k) {
        const hidtouch::Point& p = pts[k];
        if (!d.primaryDown) {
            if (!p.down) continue;
            d.primaryDown = true; d.primaryId = p.id;
        } else if (p.id != d.primaryId) continue;
        touch::Event e;
        e.down = p.down; e.x = p.x; e.y = p.y;
        d.lastX = p.x; d.lastY = p.y;
        touch::push(e);
        if (!p.down) { d.primaryDown = false; d.primaryId = -1; }
        break;
    }
}

void enumDevice(int rootPort, u32 route, int parentSlot, int parentPort, u32 speed, int tier);
void setupHub(Dev& h, int rootPort, u32 route, u32 speed, int tier);
struct Hub;
bool hubPort(Hub& hb, int p);
void dropBehindHub(Hub& hb, int p);
void releaseDev(Dev& d);

// Насколько конфигурация нам понятна: 3 - сеть CDC (ECM, NCM, RNDIS), 2 - диск, HID,
// хаб, звук, 1 - что-то стандартное, 0 - только вендорские интерфейсы.
int configScore(const u8* cfg, int total) {
    int best = 0;
    for (int i = 0; i + 1 < total; ) {
        u8 len = cfg[i], type = cfg[i + 1];
        if (len == 0) break;
        if (type == 0x04 && len >= 9) {
            u8 cls = cfg[i + 5], sub = cfg[i + 6];
            int sc = cls == 0xFF ? 0 : 1;
            if (cls == 2 && (sub == 6 || sub == 0x0D || sub == 2)) sc = 3;
            else if (cls == 0xE0 || cls == 3 || cls == 8 || cls == 9 || cls == 1) sc = 2;
            if (sc > best) best = sc;
        }
        i += len;
    }
    return best;
}

bool addressDevice(Dev& d, int rootPort, u32 route, int parentSlot, int parentPort, u32 speed) {
    Trb ev;
    u64 cmdPhys = ringPush(g_cmd, 0, 0, (9u << 10));
    ringDoorbell(0, 0);
    g_ctrlCC = waitEvent(&ev, 500, 33);
    if (g_ctrlCC != 1 || ev.param != cmdPhys) { dputs("  Enable Slot не прошла\n"); return false; }
    int slot = (ev.control >> 24) & 0xFF;
    if (slot <= 0) return false;

    d.slot = slot;
    d.devctx = reinterpret_cast<u8*>(dma());
    d.inctx  = reinterpret_cast<u8*>(dma());
    d.ctrlbuf= reinterpret_cast<u8*>(dma());
    d.ctrlPhys = virt2phys(d.ctrlbuf);
    ringInit(d.epRing);
    g_dcbaa[slot] = virt2phys(d.devctx);

    u32* icc = reinterpret_cast<u32*>(d.inctx);
    icc[1] = (1u << 0) | (1u << 1);
    u32* sctx = reinterpret_cast<u32*>(d.inctx + g_ctxSize);
    sctx[0] = (1u << 27) | (speed << 20) | (route & 0xFFFFF);
    sctx[1] = ((u32)rootPort << 16);
    if (parentSlot && (speed == 1 || speed == 2))
        sctx[2] = ((u32)parentSlot & 0xFF) | (((u32)parentPort & 0xFF) << 8);
    u8* ep0 = d.inctx + g_ctxSize * 2;
    u32* e0 = reinterpret_cast<u32*>(ep0);
    e0[1] = (4u << 3) | (3u << 1) | (portSpeedToMps(speed) << 16);
    *reinterpret_cast<u64*>(ep0 + 8) = d.epRing.phys | 1;

    u64 cp = ringPush(g_cmd, virt2phys(d.inctx), 0, (11u << 10) | ((u32)slot << 24));
    ringDoorbell(0, 0);
    g_ctrlCC = waitEvent(&ev, 500, 33);
    if (g_ctrlCC != 1 || ev.param != cp) { dputs("  Address Device не прошла\n"); return false; }
    return true;
}

void enumDevice(int rootPort, u32 route, int parentSlot, int parentPort, u32 speed, int tier) {
    // Уровни: корень 1, за пятью хабами 6 (больше строка маршрута не вмещает).
    if (g_ndev >= MAX_DEV || tier > 6) {
        dputs("  ПРЕДЕЛ: устройств "); dnum((u64)g_ndev); dputs(", уровень "); dnum((u64)tier); dputc('\n');
        klog::f("usb: предел, устройств %d, уровень %d, корень %d маршрут %x\n", g_ndev, tier, rootPort, route);
        int row = sumBegin(rootPort, route, tier, speed); (void)row;
        sumSet(g_ndev >= MAX_DEV ? "пропуск: таблица устройств полна" : "пропуск: слишком глубоко за хабами");
        return;
    }
    sumBegin(rootPort, route, tier, speed);
    Dev tmp{};
    if (!addressDevice(tmp, rootPort, route, parentSlot, parentPort, speed)) {
        sumFail(route ? "адресация за хабом" : "адресация");
        releaseDev(tmp);
        g_enumError = true;
        return;
    }
    stageAt(route == 0 ? 13 : 25);
    dputs(route ? "  [хаб] адресовано slot " : "адресовано slot "); dnum(tmp.slot); dputc('\n');

    if (!control(tmp, 0x80, 0x06, 0x0100, 0, 8, true)) { sumFail("дескриптор устройства"); g_enumError = true; releaseDev(tmp); return; }
    // У SuperSpeed в bMaxPacketSize0 лежит не размер, а степень двойки:
    // 9 означает 512 байт. Если принять девятку за размер, контроллер потом
    // отказывается читать дескрипторы, и флешки будто нет.
    u8 raw0 = tmp.ctrlbuf[7];
    u32 mps0 = speed >= 4 ? (raw0 <= 15 ? (1u << raw0) : 512u) : (raw0 ? (u32)raw0 : 8u);
    if (mps0 != portSpeedToMps(speed)) {
        dputs("  MPS0="); dnum(mps0); dputs(" (в дескрипторе "); dnum(raw0); dputs(")\n");
        memset(tmp.inctx, 0, 4096);
        u32* icc2 = reinterpret_cast<u32*>(tmp.inctx);
        icc2[1] = (1u << 1);
        u8* ep0c = tmp.inctx + g_ctxSize * 2;
        u32* e0c = reinterpret_cast<u32*>(ep0c);
        e0c[1] = (4u << 3) | (3u << 1) | (mps0 << 16);
        *reinterpret_cast<u64*>(ep0c + 8) = tmp.epRing.phys | 1;
        Trb ev2;
        u64 ecp = ringPush(g_cmd, virt2phys(tmp.inctx), 0, (13u << 10) | ((u32)tmp.slot << 24));
        ringDoorbell(0, 0);
        waitEvent(&ev2, 500, 33); (void)ecp;
    }

    const net::usbwifi::Driver* wifi = nullptr;
    int productStr = 0, numCfg = 1;
    u8 devClass[3] = {};
    u16 devRev = 0;
    if (control(tmp, 0x80, 0x06, 0x0100, 0, 18, true)) {
        productStr = tmp.ctrlbuf[15];
        memcpy(devClass, tmp.ctrlbuf + 4, 3);
        devRev = (u16)(tmp.ctrlbuf[12] | tmp.ctrlbuf[13] << 8);
        numCfg = tmp.ctrlbuf[17] ? tmp.ctrlbuf[17] : 1;
        u16 vendor = tmp.ctrlbuf[8] | ((u16)tmp.ctrlbuf[9] << 8);
        u16 product = tmp.ctrlbuf[10] | ((u16)tmp.ctrlbuf[11] << 8);
        g_lastVid = vendor; g_lastPid = product;
        tmp.vid = vendor; tmp.pid = product;
        if (g_curSum >= 0) { g_sum[g_curSum].vid = vendor; g_sum[g_curSum].pid = product; }
        if (tmp.ctrlbuf[4]) sumClass(tmp.ctrlbuf[4]);
        wifi = net::usbwifi::find(vendor, product);
        klog::f("usb: устройство %04x:%04x, порт %d\n", vendor, product, rootPort);
        if (wifi) klog::f("usb: Wi-Fi %s %04x:%04x, порт %d\n", wifi->name, vendor, product, rootPort);
    }
    // У сетевых переходников бывает несколько конфигураций: AX88179A в первой отдаёт
    // свой вендорский протокол, а во второй стандартный CDC NCM (его берёт и Linux).
    // Берём ту, где есть понятный нам класс.
    int cfgIdx = 0;
    if (numCfg > 1 && !wifi) {
        int bestScore = -1;
        for (int ci = 0; ci < numCfg && ci < 4; ++ci) {
            if (!control(tmp, 0x80, 0x06, (u16)(0x0200 | ci), 0, 9, true)) continue;
            int tl = tmp.ctrlbuf[2] | (tmp.ctrlbuf[3] << 8);
            if (tl < 9 || tl > 4096 || !control(tmp, 0x80, 0x06, (u16)(0x0200 | ci), 0, (u16)tl, true)) continue;
            int sc = configScore(tmp.ctrlbuf, tl);
            dputs("  конфигурация "); dnum((u64)ci + 1); dputs(": оценка "); dnum((u64)sc); dputc('\n');
            if (sc > bestScore) { bestScore = sc; cfgIdx = ci; }
        }
        // Другую конфигурацию берём только ради сети: диск и HID ниже включают первую.
        if (bestScore < 3) cfgIdx = 0;
    }
    if (!control(tmp, 0x80, 0x06, (u16)(0x0200 | cfgIdx), 0, 9, true)) { sumFail("дескриптор конфигурации"); g_enumError = true; releaseDev(tmp); return; }
    u8* cfg = tmp.ctrlbuf;
    int total = cfg[2] | (cfg[3] << 8);
    if (total < 9) total = 9;
    if (total > 4096) total = 4096;
    if (!control(tmp, 0x80, 0x06, (u16)(0x0200 | cfgIdx), 0, (u16)total, true)) { sumFail("полный дескриптор конфигурации"); g_enumError = true; releaseDev(tmp); return; }
    g_cfgTotal = total;
    stageAt(route == 0 ? 14 : 26);
    dputs("  дескриптор, len "); dnum(total); dputc('\n');

    bool inHid = false, isHub = false, curIfMsc = false, foundMsc = false;
    int hidProto = 0, epAddr = 0, epMps = 8, ifNum = 0, hidRepLen = 0, hidSub = 0;
    int curIfBoot = 0;
    int curProto = 0, curIfHid = 0, curSub = 0, curRepLen = 0;
    int mscIn = 0, mscInMps = 512, mscOut = 0, mscOutMps = 512, mscIf = 0;
    // Все HID-интерфейсы с прерывистой точкой: у сенсорных рамок их три (дигитайзер,
    // мышь, клавиатура), и нужен дигитайзер, а не первый попавшийся boot-интерфейс.
    struct HidIf { int ep, mps, ifNo, proto, sub, repLen; };
    constexpr int MAX_HID_IF = 6;
    HidIf hids[MAX_HID_IF];
    int nHid = 0;
    bool bootTaken = false;     // дальше смотрим только HID, как раньше после break

    NetDesc nd{}; nd.cfgValue = cfg[5];
    if (wifi) { nd.kind = 3; nd.wifi = wifi; }
    int curCls = 0, curIfNo = 0, curAlt = 0;
    for (int i = 0; i + 1 < total; ) {
        u8 len = cfg[i], type = cfg[i + 1];
        if (len == 0) { i += 1; continue; }
        if (bootTaken && type != 0x04 && type != 0x21 && type != 0x05) { i += len; continue; }
        if (type == 0x04) {
            u8 cls = cfg[i + 5], sub = cfg[i + 6], pro = cfg[i + 7];
            if (cfg[i + 3] == 0) sumClass(cls);
            if (bootTaken) {
                inHid = (cls == 3); curIfBoot = (sub == 1);
                if (inHid) { curProto = pro; curIfHid = cfg[i + 2]; curSub = sub; curRepLen = 0; }
                i += len; continue;
            }
            inHid = (cls == 3);
            curIfBoot = (sub == 1);
            curIfMsc = (cls == 8 && sub == 6 && pro == 0x50);
            if (curIfMsc && !foundMsc) mscIf = cfg[i + 2];
            if (curIfMsc) foundMsc = true;
            if (cls == 9) isHub = true;
            curCls = cls; curIfNo = cfg[i + 2]; curAlt = cfg[i + 3];
            bool rndis = (cls == 0xE0 && sub == 1 && pro == 3) || (cls == 2 && sub == 2 && pro == 0xFF) ||
                         (cls == 0xEF && sub == 4 && pro == 1);
            if (rndis && !nd.kind) { nd.kind = 1; nd.ctlIf = curIfNo; }
            if (cls == 2 && sub == 6 && !nd.kind) { nd.kind = 2; nd.ctlIf = curIfNo; }
            if (cls == 2 && sub == 0x0D && !nd.kind) { nd.kind = 4; nd.ctlIf = curIfNo; }
            if (cls == 0x0A && nd.kind && !nd.in) { nd.dataIf = curIfNo; nd.dataAlt = curAlt; }
            if (wifi && cls == 255 && curAlt == 0) { nd.dataIf = curIfNo; nd.ctlIf = curIfNo; }
            if (inHid) { curProto = pro; curIfHid = cfg[i + 2]; curSub = sub; curRepLen = 0; }
            dputs("  иф "); dnum(cfg[i + 2]); dputs(" кл="); dnum(cls);
            dputs("/"); dnum(sub); dputs(" пр="); dnum(pro); dputc('\n');
        } else if (type == 0x24 && len >= 4 && cfg[i + 2] == 0x0F && (nd.kind == 2 || nd.kind == 4)) {
            nd.macStr = cfg[i + 3];
        } else if (type == 0x21 && inHid) {
            curRepLen = cfg[i + 7] | (cfg[i + 8] << 8);
            dputs("  HID repLen="); dnum(curRepLen); dputc('\n');
        } else if (type == 0x05) {
            u8 ea = cfg[i + 2], attr = cfg[i + 3];
            u16 mps = cfg[i + 4] | (cfg[i + 5] << 8);
            dputs("  эп adr="); dhex(ea); dputs(" атр="); dhex(attr);
            dputs(" mps="); dnum(mps); dputc('\n');
            if (inHid && (ea & 0x80) && (attr & 3) == 3 && nHid < MAX_HID_IF &&
                (!nHid || hids[nHid - 1].ifNo != curIfHid))
                hids[nHid++] = HidIf{ ea & 0x0F, mps, curIfHid, curProto, curSub, curRepLen };
            if (inHid && (ea & 0x80) && (attr & 3) == 3 && !bootTaken && (!epAddr || (curIfBoot && epMps == 8))) {
                epAddr = ea & 0x0F; epMps = mps;
                // Номер интерфейса и длина описания берутся от того же интерфейса, что и
                // конечная точка: у сенсорных панелей HID-интерфейсов бывает несколько.
                hidProto = curProto; ifNum = curIfHid; hidSub = curSub; hidRepLen = curRepLen;
                if (curIfBoot) bootTaken = true;
            }
            if (bootTaken) { i += len; continue; }
            if ((curCls == 0x0A || (wifi && curCls == 255)) && nd.kind && curIfNo == nd.dataIf && (attr & 3) == 2) {
                if (ea & 0x80) { if (!nd.in) { nd.in = ea & 0x0F; nd.inMps = mps; nd.dataAlt = curAlt; } }
                else if (!nd.out) { nd.out = ea & 0x0F; nd.outMps = mps; }
            }
            if (curIfMsc && (attr & 3) == 2) {
                if (ea & 0x80) { mscIn = ea & 0x0F; mscInMps = mps; }
                else           { mscOut = ea & 0x0F; mscOutMps = mps; }
            }
        }
        i += len;
    }

    if (btusb::Desc bt; !wifi && !foundMsc && btusb::parse(cfg, total, tmp.vid, devClass, bt)) {
        note("  это BLUETOOTH\n");
        setupBt(tmp, rootPort, route, parentSlot, parentPort, speed, bt, devRev);
        return;
    }

    // Гарнитура: звук важнее её HID-кнопок громкости, которые иначе заняли бы слот.
    {
        static uac::Desc ua;
        bool uaOk = uac::parse(cfg, total, ua) && !ua.uac2 && !foundMsc;
        static uvc::Desc cam;
        if (uvc::parse(cfg, total, cam) && cam.bulk) klog::f("usb: камера на порту %d шлёт кадры обычной точкой, это пока не поддерживается\n", rootPort);
        else if (cam.nframe && cam.nalt) {
            note("  это КАМЕРА\n");
            int slot = tmp.slot, cfgValue = cfg[5];
            if (!setupCam(tmp, rootPort, route, parentSlot, parentPort, speed, cam, cfgValue, productStr)) { releaseDev(tmp); return; }
            if (uaOk && ua.cap.nalt > 0) setupMic(camDev(slot), rootPort, route, parentSlot, parentPort, speed, ua, cfgValue, productStr, true);
            return;
        }
        if (uaOk && ua.play.nalt > 0) {
            note("  это USB-ЗВУК\n");
            int slot = tmp.slot;
            setupAudio(tmp, rootPort, route, parentSlot, parentPort, speed, ua, cfg[5], productStr);
            // Гарнитура: микрофон на том же слоте второй точкой.
            if (ua.cap.nalt > 0 && uaPresent() && uaDevRef().slot == slot)
                setupMic(uaDevRef(), rootPort, route, parentSlot, parentPort, speed, ua, cfg[5], productStr, true);
            return;
        }
        // Плата рамки Мостеха отдаёт сенсор и звук одним устройством: сенсор важнее
        // микрофона, иначе панель перестаёт слушаться пальцев. Кнопки гарнитуры (короткое
        // описание HID) микрофону не мешают.
        bool bigHid = hidtouch::preferHidOverMic(hids, nHid);
        if (uaOk && ua.cap.nalt > 0 && bigHid)
            klog::f("usb: микрофон на порту %d рядом с сенсором, оставляю сенсор\n", rootPort);
        if (uaOk && ua.cap.nalt > 0 && !bigHid) {
            note("  это USB-МИКРОФОН\n");
            setupMic(tmp, rootPort, route, parentSlot, parentPort, speed, ua, cfg[5], productStr, false);
            return;
        }
        if (ua.audio && ua.uac2) {
            dputs("  USB-звук второго класса (UAC2): пока не поддерживается\n");
            klog::f("usb: звук UAC2 на порту %d пока не поддерживается\n", rootPort);
        }
    }

    // Телефон отдаёт сразу и модем, и свою пустую "флешку". Модем нужнее:
    // накопитель без носителя только зря держит слот и тормозит перебор.
    if (foundMsc && mscIn && mscOut && !(nd.kind && nd.in && nd.out)) {
        note("  это USB-НАКОПИТЕЛЬ\n");
        setupMsc(tmp, rootPort, route, parentSlot, parentPort, speed, mscIn, mscInMps, mscOut, mscOutMps, mscIf);
        return;
    }
    if (nd.kind && nd.in && nd.out) {
        note(nd.kind == 1 ? "  это USB-МОДЕМ (RNDIS)\n" : nd.kind == 4 ? "  это USB-СЕТЬ (CDC-NCM)\n" : "  это USB-МОДЕМ (CDC-ECM)\n");
        setupNet(tmp, rootPort, route, parentSlot, parentPort, speed, nd);
        return;
    }
    if (isHub) { note("  это ХАБ\n"); setupHub(tmp, rootPort, route, speed, tier); return; }
    if (!epAddr) {
        note("  пропуск: драйвера нет (не HID, не диск, не хаб, не сеть)\n");
        dputs("  дамп дескриптора:\n  ");
        for (int i = 0; i < total; ++i) { dhex(cfg[i]); dputc(' '); if ((i & 15) == 15) dputs("\n  "); }
        dputc('\n');
        releaseDev(tmp);
        return;
    }
    // Из нескольких HID-интерфейсов берём самый полезный: сенсор, потом мышь, потом
    // клавиатура. Служебные (вендорские, телефония, кнопки громкости) не годятся: раньше
    // такой мог стать главным и записаться в клавиатуры.
    // Конфигурацию ставим до чтения описаний: Android-плата рамки Мостеха (CVT 1ff7:0f27,
    // USB gadget) на HID-запросы в несконфигурированном состоянии молчит до таймаута,
    // и сенсорный интерфейс 1 выпадал как служебный. Linux тоже читает их после.
    const u16 cfgValue = (u16)(nd.cfgValue ? nd.cfgValue : 1);
    bool configured = false;
    auto readRepDesc = [&](Dev& dv, int ifNo, int len) {
        if (control(dv, 0x81, 0x06, 0x2200, (u16)ifNo, (u16)len, true)) return true;
        msleep(50);
        return control(dv, 0x81, 0x06, 0x2200, (u16)ifNo, (u16)len, true);
    };
    if (nHid > 1) {
        if (control(tmp, 0x00, 0x09, cfgValue, 0, 0, false)) configured = true;
        else ctrlFail("SET_CONFIGURATION до описаний HID");
        int bestScore = -1, curScore = -1, bestK = -1;
        for (int k = 0; k < nHid; ++k) {
            const HidIf& h = hids[k];
            if (h.repLen <= 0 || h.repLen > 4096) continue;
            if (!readRepDesc(tmp, h.ifNo, h.repLen)) { ctrlFail("описание отчётов HID"); continue; }
            saveHidDesc(h.ifNo, tmp.ctrlbuf, h.repLen);
            int kinds = hidtouch::classify(tmp.ctrlbuf, h.repLen);
            int score = hidtouch::kindScore(kinds);
            if (!score && h.sub == 1 && (h.proto == 1 || h.proto == 2)) score = 1;   // загрузочный без описания
            dputs("  HID иф "); dnum(h.ifNo); dputs(" точка "); dhex((u8)(0x80 | h.ep));
            dputs(" mps "); dnum((u64)h.mps); dputs(": ");
            dputs(score == 3 ? "сенсор" : score == 2 ? "мышь" : score == 1 ? "клавиатура" : "служебный");
            dputc('\n');
            if (h.ifNo == ifNum) curScore = score;
            if (score > bestScore) { bestScore = score; bestK = k; }
        }
        // Уже выбранный (загрузочный) интерфейс оставляем, если он не хуже лучшего.
        if (bestK >= 0 && bestScore > curScore) {
            const HidIf& h = hids[bestK];
            epAddr = h.ep; epMps = h.mps; ifNum = h.ifNo;
            hidProto = h.proto; hidSub = h.sub; hidRepLen = h.repLen;
        }
        klog::f("usb: %04x:%04x, главный HID-интерфейс %d из %d, порт %d\n", tmp.vid, tmp.pid, ifNum, nHid, rootPort);
    }
    if (route == 0) stageAt(15);

    Dev& d = g_dev[g_ndev];
    d = tmp;
    d.hc = g_curHc;
    d.rootPort = rootPort;
    d.route = route;
    d.epDci = epAddr * 2 + 1;
    d.reportLen = (epMps > 0 && epMps <= 1024) ? epMps : 8;
    ringInit(d.intRing);

    if (!configured) control(d, 0x00, 0x09, cfgValue, 0, 0, false);

    int detType = 0, firstPage = -1, firstUsage = -1;
    if (hidRepLen > 0 && hidRepLen <= 4096 && readRepDesc(d, ifNum, hidRepLen)) {
        saveHidDesc(ifNum, d.ctrlbuf, hidRepLen);
        const u8* rp = d.ctrlbuf; int page = 0;
        hidinput::parse(d.ctrlbuf, hidRepLen, d.in);
        for (int i = 0; i + 1 < hidRepLen; ) {
            u8 b = rp[i];
            if (b == 0xFE) { i += 3 + rp[i + 1]; continue; }
            u8 sz = b & 3; if (sz == 3) sz = 4;
            u8 tt = b & 0xFC;
            if (tt == 0x04) page = rp[i + 1];
            else if (tt == 0x08) {
                if (firstPage < 0) { firstPage = page; firstUsage = rp[i + 1]; }
                if (page == 1 && rp[i + 1] == 0x06) { detType = 1; break; }
                if (page == 1 && rp[i + 1] == 0x02) { detType = 2; break; }
            }
            i += 1 + sz;
        }
        // Сенсор важнее мыши и клавиатуры, описанных в том же интерфейсе (Мостех, иф 1).
        if (hidtouch::parse(d.ctrlbuf, hidRepLen, d.touch)) {
            detType = 3;
            dputs(d.touch.touch ? "  СЕНСОР: касаний " : "  абсолютный указатель, касаний ");
            dnum(d.touch.contacts); dputs(" отчёт "); dnum(d.touch.reportId);
            dputs(" X@"); dnum(d.touch.c[0].x.bit); dputs(" до "); dnum(d.touch.c[0].x.max);
            dputs(" режим "); dnum(d.touch.modeReportId < 0 ? 0 : d.touch.modeReportId);
            dputs(" запасные отчёты:");
            for (int k = 0; k < d.touch.nextra; ++k) { dputc(' '); dnum((u64)d.touch.extra[k].reportId); }
            if (d.touch.ptrReport > 0) { dputs(" мышь "); dnum((u64)d.touch.ptrReport); }
            dputs(" длина "); dnum((u64)d.touch.inBytes); dputc('\n');
        }
        dputs("  usage page="); dnum(firstPage < 0 ? 0 : firstPage);
        dputs(" usage="); dnum(firstUsage < 0 ? 0 : firstUsage);
        dputs(" rep[0..15]: ");
        for (int i = 0; i < hidRepLen && i < 16; ++i) { dhex(d.ctrlbuf[i]); dputc(' '); }
        dputc('\n');
    }

    d.type = detType ? detType : ((hidProto == 2) ? 2 : 1);
    d.ifNum = ifNum;

    d.input = (detType >= 1 && detType <= 3) || (hidSub == 1 && (hidProto == 1 || hidProto == 2));
    if (!d.input) {
        // Служебный HID (камера, кнопки громкости, вендорский канал): не клавиатура и не
        // мышь. Слот отдаём, в таблицу устройств не пишем.
        note("  пропуск: служебный HID, ввода нет\n");
        klog::f("usb: %04x:%04x иф %d: служебный HID, пропуск\n", d.vid, d.pid, ifNum);
        releaseDev(d);
        return;
    }

    if (d.input) {
        if (d.type == 3) {
            // SET_PROTOCOL есть только у загрузочных интерфейсов (клавиатура, мышь).
            // Сенсор на него отвечает STALL, а дальше не проходило включение режима.
            if (hidSub == 1) control(d, 0x21, 0x0B, 1, ifNum, 0, false);
            // Дальше как Linux (hid-multitouch, на Мостехе в РОСЕ сенсор с ним работает):
            // SET_IDLE 0, чтение Feature с наибольшим числом касаний, потом режим.
            control(d, 0x21, 0x0A, 0, ifNum, 0, false);
            if (d.touch.maxReportId >= 0) {
                u16 len = (u16)(d.touch.maxBytes + (d.touch.maxReportId ? 1 : 0));
                if (control(d, 0xA1, 0x01, (u16)((3u << 8) | (u8)d.touch.maxReportId), ifNum, len, true)) {
                    dputs("  касаний не больше "); dnum((u64)d.ctrlbuf[d.touch.maxReportId ? 1 : 0]); dputc('\n');
                } else ctrlFail("GET_REPORT Contact Count Maximum");
            }
            // Режим multitouch: без него многие панели шлют только эмуляцию мыши.
            int n = hidtouch::modeReport(d.touch, d.ctrlbuf, 64);
            if (n) {
                bool ok = control(d, 0x21, 0x09, (u16)((3u << 8) | (u8)d.touch.modeReportId), ifNum, (u16)n, false);
                if (!ok) {
                    msleep(20);
                    n = hidtouch::modeReport(d.touch, d.ctrlbuf, 64);
                    ok = control(d, 0x21, 0x09, (u16)((3u << 8) | (u8)d.touch.modeReportId), ifNum, (u16)n, false);
                }
                if (!ok) ctrlFail("SET_REPORT режим multitouch");
                d.mode = ok ? 1 : 2;
                dputs(ok ? "  режим multitouch включён\n" : "  режим multitouch: панель не приняла\n");
                klog::f(ok ? "usb: сенсор, режим multitouch включён\n" : "usb: сенсор, режим multitouch не принят\n");
            }
            // Отчёт на десять пальцев бывает длиннее пакета: ждём его целиком.
            if (d.touch.inBytes > d.reportLen && d.touch.inBytes <= 1024) d.reportLen = d.touch.inBytes;
            touch::setPresent();
        } else if (d.type == 2) {
            if (hidSub == 1) control(d, 0x21, 0x0B, 1, ifNum, 0, false);
            const hidinput::Mouse& m = d.in.mouse;
            d.byMap = m.mouseLayout;
            if (d.byMap) {
                dputs("  мышь X@"); dnum(m.xBit); dputc('/'); dnum(m.xSize);
                dputs(" Y@"); dnum(m.yBit); dputc('/'); dnum(m.ySize);
                dputs(" btn@"); dnum(m.btnBit); dputs(" id="); dnum(m.reportId); dputc('\n');
            } else dputs("  мышь: раскладку не разобрал (фолбэк на boot)\n");
        } else {
            // Клавиатура с громкостью или мышью в том же интерфейсе: загрузочный режим их отрезал бы.
            d.byMap = d.in.needsReports();
            control(d, 0x21, 0x0B, d.byMap ? 1 : 0, ifNum, 0, false);
        }
        control(d, 0x21, 0x0A, 0, ifNum, 0, false);
    }

    memset(d.inctx, 0, 4096);
    u32* icc = reinterpret_cast<u32*>(d.inctx);
    icc[1] = (1u << 0) | (1u << d.epDci);
    u32* sctx = reinterpret_cast<u32*>(d.inctx + g_ctxSize);
    sctx[0] = ((u32)d.epDci << 27) | (speed << 20) | (route & 0xFFFFF);
    sctx[1] = ((u32)rootPort << 16);
    if (parentSlot && (speed == 1 || speed == 2))
        sctx[2] = ((u32)parentSlot & 0xFF) | (((u32)parentPort & 0xFF) << 8);
    u8* epc = d.inctx + g_ctxSize * (d.epDci + 1);
    u32* ec = reinterpret_cast<u32*>(epc);
    ec[1] = (7u << 3) | (3u << 1) | ((u32)epMps << 16);
    ec[0] = (3u << 16);
    ec[4] = (u32)epMps | ((u32)epMps << 16);
    *reinterpret_cast<u64*>(epc + 8) = d.intRing.phys | 1;

    Trb ev;
    u64 cp2 = ringPush(g_cmd, virt2phys(d.inctx), 0, (12u << 10) | ((u32)d.slot << 24));
    ringDoorbell(0, 0);
    g_ctrlCC = waitEvent(&ev, 500, 33);
    if (g_ctrlCC != 1 || ev.param != cp2) {
        sumFail("Configure Endpoint для HID");
        releaseDev(d);
        g_enumError = true;
        return;
    }

    d.report = d.ctrlbuf; d.reportPhys = d.ctrlPhys; d.used = true;
    ++g_ndev;
    stageAt(30);
    dputs(d.type == 1 ? "  >>> КЛАВИАТУРА подключена!\n" : d.type == 3 ? "  >>> СЕНСОР подключён!\n" : "  >>> МЫШЬ подключена!\n");
    {
        Line l;
        l.s(d.type == 1 ? "клавиатура" : d.type == 2 ? "мышь" : d.touch.touch ? "СЕНСОР" : "абс. указатель");
        l.s(", иф ").u((u64)ifNum).s(", точка ").x(0x80u | (u32)epAddr, 2).s(", длина ").u((u64)d.reportLen);
        if (d.type == 3) {
            l.s(", отчёт ").u((u64)d.touch.reportId);
            for (int k = 0; k < d.touch.nextra; ++k) l.s("+").u((u64)d.touch.extra[k].reportId);
            if (d.touch.ptrReport > 0) l.s("+мышь ").u((u64)d.touch.ptrReport);
            l.s(d.mode == 1 ? ", режим принят" : d.mode == 2 ? ", режим НЕ принят" : ", без режима");
        }
        sumSet(l.b);
    }

    // Остальные HID-интерфейсы: у рамки это мышиный режим (пока сенсор не включён в
    // multitouch, касания идут только туда) и кнопки. Слушаем все сразу.
    int maxDci = d.epDci;
    for (int k = 0; k < nHid && g_ndev < MAX_DEV; ++k) {
        const HidIf& h = hids[k];
        if (h.ifNo == ifNum || h.repLen <= 0 || h.repLen > 4096) continue;
        if (!readRepDesc(d, h.ifNo, h.repLen)) { ctrlFail("описание отчётов HID (второй интерфейс)"); continue; }
        Dev& s2 = g_dev[g_ndev];
        s2 = Dev{};
        s2.secondary = true;
        s2.slot = d.slot; s2.hc = d.hc; s2.rootPort = d.rootPort; s2.route = d.route; s2.vid = d.vid; s2.pid = d.pid;
        s2.devctx = d.devctx; s2.inctx = d.inctx; s2.ctrlbuf = d.ctrlbuf; s2.ctrlPhys = d.ctrlPhys;
        s2.ifNum = h.ifNo;
        int t = 0;
        hidtouch::Layout L;
        int kinds = hidtouch::classify(d.ctrlbuf, h.repLen);
        bool boot = h.sub == 1;
        if (hidtouch::parse(d.ctrlbuf, h.repLen, L)) { t = 3; s2.touch = L; touch::setPresent(); }
        else if ((kinds & hidtouch::KIND_KEYBOARD) || (boot && h.proto == 1)) t = 1;
        else if ((kinds & hidtouch::KIND_MOUSE) || (boot && h.proto == 2)) t = 2;
        hidinput::parse(d.ctrlbuf, h.repLen, s2.in);
        if (!t && s2.in.media) t = 1;                    // только громкость и плеер
        s2.byMap = t == 1 ? s2.in.keys || s2.in.media : s2.in.mouse.mouseLayout;
        if (!t) {
            dputs("  иф "); dnum((u64)h.ifNo); dputs(": служебный HID, не слушаем\n");
            s2 = Dev{};
            continue;
        }
        s2.type = t; s2.input = true;
        s2.epDci = h.ep * 2 + 1;
        s2.reportLen = (h.mps > 0 && h.mps <= 1024) ? h.mps : 8;
        if (t == 3 && s2.touch.inBytes > s2.reportLen && s2.touch.inBytes <= 1024) s2.reportLen = s2.touch.inBytes;
        s2.report = reinterpret_cast<u8*>(dma());
        s2.reportPhys = virt2phys(s2.report);
        ringInit(s2.intRing);
        if (boot) control(d, 0x21, 0x0B, s2.byMap ? 1 : 0, (u16)h.ifNo, 0, false);
        control(d, 0x21, 0x0A, 0, (u16)h.ifNo, 0, false);
        if (s2.epDci > maxDci) maxDci = s2.epDci;
        memset(d.inctx, 0, 4096);
        u32* ic2 = reinterpret_cast<u32*>(d.inctx);
        ic2[1] = (1u << 0) | (1u << s2.epDci);
        u32* sc2 = reinterpret_cast<u32*>(d.inctx + g_ctxSize);
        sc2[0] = ((u32)maxDci << 27) | (speed << 20) | (route & 0xFFFFF);
        sc2[1] = ((u32)rootPort << 16);
        if (parentSlot && (speed == 1 || speed == 2))
            sc2[2] = ((u32)parentSlot & 0xFF) | (((u32)parentPort & 0xFF) << 8);
        u32* e2 = reinterpret_cast<u32*>(d.inctx + g_ctxSize * (s2.epDci + 1));
        e2[1] = (7u << 3) | (3u << 1) | ((u32)h.mps << 16);
        e2[0] = (3u << 16);
        e2[4] = (u32)h.mps | ((u32)h.mps << 16);
        *reinterpret_cast<u64*>(reinterpret_cast<u8*>(e2) + 8) = s2.intRing.phys | 1;
        Trb ev3;
        u64 cp3 = ringPush(g_cmd, virt2phys(d.inctx), 0, (12u << 10) | ((u32)d.slot << 24));
        ringDoorbell(0, 0);
        if (waitEvent(&ev3, 500, 33) != 1 || ev3.param != cp3) { freePage(s2.report); freePage(s2.intRing.trb); s2 = Dev{}; continue; }
        s2.used = true;
        ++g_ndev;
        dputs("  + иф "); dnum(h.ifNo); dputs(t == 3 ? (s2.touch.absPointer ? ": абсолютный указатель\n" : ": сенсор\n") : t == 1 ? ": клавиатура\n" : ": мышь\n");
        ringPush(s2.intRing, s2.reportPhys, s2.reportLen, (1u << 10) | (1u << 5) | (1u << 2));
        ringDoorbell(s2.slot, s2.epDci);
    }

    ringPush(d.intRing, d.reportPhys, d.reportLen, (1u << 10) | (1u << 5) | (1u << 2));
    ringDoorbell(d.slot, d.epDci);

    u32* epout = reinterpret_cast<u32*>(d.devctx + g_ctxSize * d.epDci);
    dputs("  EP dci="); dnum((u64)d.epDci);
    dputs(" mps="); dnum((u64)epMps);
    dputs(" состояние="); dnum((u64)(epout[0] & 0x7)); dputc('\n');
}

// Хаб USB 2.0 и USB 3.0 настраиваются по-разному: у SuperSpeed свой дескриптор
// (0x2A вместо 0x29), ему надо сказать глубину (SET_HUB_DEPTH), статус порта у него
// раскладывается иначе, а устройство за ним всегда SuperSpeed. Раньше хаб USB 3.0
// получал запрос 0x29, отвечал STALL, и код молча выходил: на Мостехе все внешние
// порты за такими хабами, поэтому флешку не было видно ни в одном.
void setupHub(Dev& h, int rootPort, u32 route, u32 speed, int tier) {
    Trb ev;
    stageAt(20);
    bool ss = speed >= 4;
    int hubRow = g_curSum;
    if (!control(h, 0x00, 0x09, 1, 0, 0, false)) ctrlFail("SET_CONFIGURATION хаба");
    u16 dtype = ss ? 0x2A00 : 0x2900;
    u16 dlen = ss ? 12 : 8;
    if (!control(h, 0xA0, 0x06, dtype, 0, dlen, true)) {
        sumFail(ss ? "дескриптор хаба USB 3.0 (0x2A)" : "дескриптор хаба (0x29)");
        // Вдруг хаб назвался не той скоростью: пробуем второй вид дескриптора.
        ss = !ss;
        dtype = ss ? 0x2A00 : 0x2900;
        dlen = ss ? 12 : 8;
        if (!control(h, 0xA0, 0x06, dtype, 0, dlen, true)) {
            sumFail("дескриптор хаба, оба вида");
            releaseDev(h);
            g_enumError = true;
            return;
        }
        dputs("  хаб ответил на дескриптор другого вида\n");
    }
    int nports = h.ctrlbuf[2];
    int pwrGood = (int)h.ctrlbuf[5] * 2;
    if (nports < 1 || nports > 15) {
        dputs("ХАБ: плохой дескриптор, портов "); dnum((u64)nports); dputc('\n');
        sumSet("ОТКАЗ: плохой дескриптор хаба");
        releaseDev(h);
        return;
    }
    stageAt(21);
    dputs(ss ? "ХАБ USB 3.0: портов " : "ХАБ: портов "); dnum(nports);
    dputs(", уровень "); dnum((u64)tier); dputc('\n');
    klog::f("usb: хаб%s на корне %d, маршрут %x, уровень %d, портов %d\n", ss ? " USB 3.0" : "", rootPort, route, tier, nports);

    memset(h.inctx, 0, 4096);
    u32* icc = reinterpret_cast<u32*>(h.inctx);
    icc[1] = (1u << 0);
    u32* sctx = reinterpret_cast<u32*>(h.inctx + g_ctxSize);
    sctx[0] = (1u << 27) | (speed << 20) | (route & 0xFFFFF) | (1u << 26);
    sctx[1] = ((u32)rootPort << 16) | ((u32)nports << 24);
    u64 hcp = ringPush(g_cmd, virt2phys(h.inctx), 0, (12u << 10) | ((u32)h.slot << 24));
    ringDoorbell(0, 0);
    g_ctrlCC = waitEvent(&ev, 500, 33);
    if (g_ctrlCC != 1 || ev.param != hcp) {
        sumFail("Configure Endpoint хаба");
        releaseDev(h);
        g_enumError = true;
        return;
    }
    // Глубина хаба USB 3.0 (0 - прямо в корне): по ней хаб выбирает свою тетраду в
    // строке маршрута. Без неё пакеты к устройствам за хабом уходят не туда.
    if (ss && !control(h, 0x20, 12, (u16)(tier - 1), 0, 0, false)) ctrlFail("SET_HUB_DEPTH");
    stageAt(22);
    dputs("ХАБ настроен, питаю порты\n");

    for (int p = 1; p <= nports; ++p)
        if (!control(h, 0x23, 0x03, 8, p, 0, false)) ctrlFail("питание порта хаба");
    msleep(pwrGood > 100 ? pwrGood : 100);
    {
        Line l;
        l.s(ss ? "хаб USB 3.0, портов " : "хаб USB 2.0, портов ").u((u64)nports);
        if (hubRow >= 0 && hubRow < MAX_SUM) { g_curSum = hubRow; sumSet(l.b); }
    }

    // Запоминаем хаб, чтобы потом опрашивать его порты. Если таблица полна, обходим
    // порты один раз, как раньше.
    Hub local;
    Hub* hb = &local;
    for (auto& x : g_hub) if (!x.used) { hb = &x; break; }
    if (hb == &local) dputs("  таблица хабов полна, порты обойду один раз\n");
    *hb = Hub{};
    hb->used = hb != &local;
    hb->dev = h;
    hb->hc = g_curHc; hb->rootPort = rootPort; hb->tier = tier; hb->nports = nports;
    hb->route = route; hb->speed = speed; hb->ss = ss;
    for (int p = 1; p <= nports && g_ndev < MAX_DEV; ++p) hubPort(*hb, p);
}

// Снять флаги изменений порта хаба (каждый своим CLEAR_FEATURE), иначе часть хабов не
// сообщает о следующих событиях.
void hubClearChanges(Hub& hb, int p, u16 chg) {
    Dev& h = hb.dev;
    if (chg & (1u << 0)) control(h, 0x23, 0x01, 16, (u16)p, 0, false);          // C_PORT_CONNECTION
    if (chg & (1u << 3)) control(h, 0x23, 0x01, 19, (u16)p, 0, false);          // C_PORT_OVER_CURRENT
    if (chg & (1u << 4)) control(h, 0x23, 0x01, 20, (u16)p, 0, false);          // C_PORT_RESET
    if (hb.ss) {
        if (chg & (1u << 5)) control(h, 0x23, 0x01, 29, (u16)p, 0, false);      // C_BH_PORT_RESET
        if (chg & (1u << 6)) control(h, 0x23, 0x01, 25, (u16)p, 0, false);      // C_PORT_LINK_STATE
        if (chg & (1u << 7)) control(h, 0x23, 0x01, 26, (u16)p, 0, false);      // C_PORT_CONFIG_ERROR
    } else {
        if (chg & (1u << 1)) control(h, 0x23, 0x01, 17, (u16)p, 0, false);      // C_PORT_ENABLE
        if (chg & (1u << 2)) control(h, 0x23, 0x01, 18, (u16)p, 0, false);      // C_PORT_SUSPEND
    }
}

bool hubPortStatus(Hub& hb, int p, u16& st, u16& chg) {
    Dev& h = hb.dev;
    if (!control(h, 0xA3, 0x00, 0, (u16)p, 4, true)) return false;
    st = h.ctrlbuf[0] | (h.ctrlbuf[1] << 8);
    chg = h.ctrlbuf[2] | (h.ctrlbuf[3] << 8);
    return true;
}

// Пятый порт USB 2.0 у хабов VIA (2109:2817) внутренний: там "билборд" 2109:8817, который
// только рассказывает о режимах Type-C. На запросы он то и дело молчит до таймаута, а поток
// USB в это время не читает сенсор и не кормит звук. Наружу порт не выведен, не трогаем.
bool billboardPort(const Hub& hb, int p) {
    return !hb.ss && hb.nports == 5 && p == 5 && hb.dev.vid == 0x2109 && hb.dev.pid == 0x2817;
}

// Один порт хаба: завести новое устройство или убрать отключённое. false - хаб не ответил.
bool hubPort(Hub& hb, int p) {
    if (billboardPort(hb, p)) return true;
    u16 st = 0, chg = 0;
    if (!hubPortStatus(hb, p, st, chg)) {
        if (hb.statusFails[p] < 3) { ++hb.statusFails[p]; dputs("хаб-порт "); dnum(p); dputs(": "); ctrlFail("GET_PORT_STATUS"); }
        return false;
    }
    u16 bit = (u16)(1u << p);
    bool conn = st & 1;
    // Сменилось подключение, а мы считаем порт занятым: устройство передёрнули.
    if ((hb.live & bit) && (!conn || (chg & 1))) {
        dputs("хаб-порт "); dnum(p); dputs(": устройство ушло\n");
        klog::f("usb: хаб (корень %d, маршрут %x) порт %d: устройство отключено\n", hb.rootPort, hb.route, p);
        dropBehindHub(hb, p);
        hb.live &= (u16)~bit;
    }
    if (chg) hubClearChanges(hb, p, chg);
    if (!conn) { hb.tries[p] = 0; return true; }
    if ((hb.live & bit) || hb.tries[p] >= 5 || g_ndev >= MAX_DEV) return true;
    if (hb.fails[p] >= HUB_PORT_GIVE_UP) return true;

    u32 droute = hb.route | ((u32)p << (4 * (hb.tier - 1)));
    dputs("хаб-порт "); dnum(p); dputs(hb.ss ? " (USB 3.0)" : ""); dputs(": статус="); dhex((u8)(st >> 8)); dhex((u8)st);
    dputs(" изм="); dhex((u8)(chg >> 8)); dhex((u8)chg);
    if (hb.ss) { dputs(" связь "); dnum((u64)((st >> 5) & 0xF)); }
    dputc('\n');
    stageAt(23);
    // Связь SuperSpeed в SS.Inactive (6) или Compliance (10) обычным сбросом не поднять,
    // нужен тёплый (BH_PORT_RESET). Иначе обычный PORT_RESET.
    u32 pls = (st >> 5) & 0xF;
    bool warm = hb.ss && (pls == 6 || pls == 10 || hb.tries[p] >= 2);
    if (!control(hb.dev, 0x23, 0x03, warm ? 28 : 4, (u16)p, 0, false)) ctrlFail(warm ? "BH_PORT_RESET" : "PORT_RESET");
    bool ok = false;
    for (int i = 0; i < 50; ++i) {
        msleep(10);
        if (!hubPortStatus(hb, p, st, chg)) break;
        if ((st & 2) && !(st & (1u << 4))) { ok = true; break; }     // включён и сброс кончился
    }
    if (chg) hubClearChanges(hb, p, chg);
    if (!ok) {
        dputs("хаб-порт "); dnum(p); dputs(": не включился, статус="); dhex((u8)(st >> 8)); dhex((u8)st); dputc('\n');
        int row = sumBegin(hb.rootPort, droute, hb.tier + 1, 0);
        Line l; l.s("ОТКАЗ: порт хаба не включился после сброса, статус ").x(st, 4);
        if (hb.ss) l.s(", связь ").u((u64)((st >> 5) & 0xF));
        g_sum[row].what[0] = 0; sumSet(l.b);
        ++hb.tries[p];
        return true;
    }
    // Скорость: у порта хаба USB 3.0 устройство всегда SuperSpeed (4), у USB 2.0 - по
    // битам 9 (low) и 10 (high). Бит 9 у SuperSpeed значит питание, не скорость.
    u32 dspeed = hb.ss ? 4 : (st & (1 << 10)) ? 3 : ((st & (1 << 9)) ? 2 : 1);
    msleep(hb.ss ? 20 : 30);
    stageAt(24);
    dputs("хаб-порт "); dnum(p); dputs(": сброшен, speed "); dnum(dspeed); dputc('\n');
    // Транслятор (TT) нужен только медленным устройствам за высокоскоростным хабом.
    int ttSlot = (hb.speed == 3) ? hb.dev.slot : 0;
    bool oldErr = g_enumError;
    int oldRow = g_curSum;
    g_enumError = false;
    enumDevice(hb.rootPort, droute, ttSlot, p, dspeed, hb.tier + 1);
    g_curSum = oldRow;
    klog::f("usb: хаб (корень %d, маршрут %x, уровень %d) порт %d: устройство, скорость %d%s\n",
            hb.rootPort, hb.route, hb.tier, p, (int)dspeed, g_enumError ? ", ошибка, повторю" : "");
    if (g_enumError) {
        ++hb.tries[p];
        if (++hb.fails[p] == HUB_PORT_GIVE_UP)
            klog::f("usb: хаб (корень %d, маршрут %x) порт %d: %d отказов, порт больше не трогаю\n",
                    hb.rootPort, hb.route, p, HUB_PORT_GIVE_UP);
        dputs("  хаб-порт: повторю позже\n");
    }
    else { hb.live |= bit; hb.tries[p] = 0; }
    // Ошибку за хабом повторяет сам хаб: корневой порт трогать нельзя, иначе всё,
    // что за хабом уже заведено, заведётся второй раз.
    g_enumError = oldErr;
    return true;
}

void setupPort(int port, bool retry) {
    u64 psoff = 0x400 + (u64)(port - 1) * 0x10;
    u32 sc = rd(g_op, psoff);
    if (!(sc & 1)) return;
    stageAt(10);

    u32 pls = (sc >> 5) & 0xF;
    if (pls == 6 || pls == 10) {
        wr(g_op, psoff, (sc & 0x0E00C3E0) | (1u << 31));
        for (int i = 0; i < 100; ++i) { if (rd(g_op, psoff) & (1u << 19)) break; msleep(2); }
        sc = rd(g_op, psoff);
        wr(g_op, psoff, (sc & 0x0E00C3E0) | 0x00FE0000u);
        sc = rd(g_op, psoff);
    }

    if (!(sc & (1u << 1)) || retry) {
        wr(g_op, psoff, (sc & 0x0E00C3E0) | (1u << 4));
        for (int i = 0; i < 150; ++i) { if ((rd(g_op, psoff) & 0x12) == 0x02) break; msleep(2); }
        msleep(20);
        sc = rd(g_op, psoff);
        wr(g_op, psoff, (sc & 0x0E00C3E0) | (sc & 0x00FE0000u));
        sc = rd(g_op, psoff);
    }
    if (!(sc & (1u << 1))) {
        dputs("корень-порт "); dnum((u64)port); dputs(": не включился, PORTSC "); 
        dhex((u8)(sc >> 24)); dhex((u8)(sc >> 16)); dhex((u8)(sc >> 8)); dhex((u8)sc); dputc('\n');
        sumBegin(port, 0, 1, 0);
        Line l; l.s("ОТКАЗ: корневой порт не включился, PORTSC ").x(sc, 8);
        sumSet(l.b);
        g_enumError = true;
        return;
    }
    stageAt(11);
    u32 speed = (sc >> 10) & 0xF;
    stageAt(12);
    dputs("корень-порт "); dnum(port); dputs(": устройство, speed "); dnum(speed); dputc('\n');
    enumDevice(port, 0, 0, 0, speed, 1);
}

struct HotEvent { int type; bool attached; };
HotEvent g_hot[8];
int g_hotHead = 0, g_hotTail = 0;

// В событиях подключения 3 - накопитель, поэтому сенсор (Dev::type 3) идёт под своим номером.
constexpr int HOT_TOUCH = 4;
constexpr int HOT_AUDIO = 5;
constexpr int HOT_CAMERA = 6;

void pushHot(int type, bool attached) {
    g_hot[g_hotHead] = { type, attached };
    g_hotHead = (g_hotHead + 1) & 7;
    if (g_hotHead == g_hotTail) g_hotTail = (g_hotTail + 1) & 7;
}

void freePage(void* v) { if (v) pmm::free(virt2phys(v)); }

void releaseDev(Dev& d) {
    if (d.secondary) {
        freePage(d.intRing.trb);
        freePage(d.report);
        d = Dev{};
        return;
    }
    if (d.slot) {
        Trb ev;
        u64 cp = ringPush(g_cmd, 0, 0, (10u << 10) | ((u32)d.slot << 24));
        ringDoorbell(0, 0);
        waitEvent(&ev, 200, 33, cp);
        if (g_dcbaa) g_dcbaa[d.slot] = 0;
    }
    freePage(d.epRing.trb);
    freePage(d.intRing.trb);
    freePage(d.devctx);
    freePage(d.inctx);
    freePage(d.ctrlbuf);
    d = Dev{};
}

// Устройства нет или оно сбилось: отпустить всё, что на нём было нажато.
void releaseKeys(Dev& d) {
    if (d.type == 3) return;
    keyboard::usbReset(d.usbKeyPrevious);
    const u8 none[keyboard::USB_MEDIA] = {};
    keyboard::usbMedia(none, d.media);
}

// Убрать устройство i из таблицы. Запасные интерфейсы стоят сразу за основным и
// освобождаются раньше него: основной отдаёт общий слот и страницы.
void removeDev(int i) {
    int type = g_dev[i].type;
    releaseKeys(g_dev[i]);
    if (type == 2) mouse::resetUsbState();
    releaseDev(g_dev[i]);
    for (int k = i + 1; k < g_ndev; ++k) g_dev[k - 1] = g_dev[k];
    g_dev[--g_ndev] = Dev{};
    pushHot(type == 3 ? HOT_TOUCH : type, false);
    if (type == 2) {
        bool anyMouse = false;
        for (int k = 0; k < g_ndev; ++k) if (g_dev[k].type == 2) anyMouse = true;
        if (!anyMouse) mouse::rearmAbsolute();
    }
}

// Строки сводки об ушедших устройствах: пусть остаются (видно, что было), но с пометкой.
void sumGone(int hc, int rootPort, u32 route, u32 mask) {
    for (auto& r : g_sum)
        if (r.used && r.hc == hc && r.rootPort == rootPort && (r.route & mask) == route)
            scopy(r.what, sizeof(r.what), "отключено");
}

// Всё, что висит на порту p хаба hb, включая хабы глубже.
void dropBehindHub(Hub& hb, int p) {
    u32 droute = hb.route | ((u32)p << (4 * (hb.tier - 1)));
    u32 mask = hb.tier >= 5 ? 0xFFFFFu : ((1u << (4 * hb.tier)) - 1);
    sumGone(hb.hc, hb.rootPort, droute, mask);
    // Флешка за хабом: раньше убирались только HID, и вынутая флешка оставалась в
    // системе призраком.
    for (auto& m : g_msc)
        if (m.present && m.hc == hb.hc && m.rootPort == hb.rootPort && m.route && (m.route & mask) == droute) {
            m.present = false;
            pushHot(3, false);
        }
    auto behind = [&](int hc, int rp, u32 r) { return hc == hb.hc && rp == hb.rootPort && (r & mask) == droute; };
    for (int pass = 0; pass < 2; ++pass)          // сначала запасные интерфейсы, потом основные
        for (int i = g_ndev - 1; i >= 0; --i) {
            Dev& d = g_dev[i];
            if (d.secondary == (pass == 0) && behind(d.hc, d.rootPort, d.route)) removeDev(i);
        }
    for (auto& x : g_hub) if (x.used && &x != &hb && behind(x.hc, x.rootPort, x.route)) {
        releaseDev(x.dev);
        x = Hub{};
    }
    // Сетевые адаптеры за хабом: иначе поток USB продолжал слать им запросы и ждать таймаутов.
    if (g_uwifi.present && g_uwifi.route && behind(g_uwifi.hc, g_uwifi.rootPort, g_uwifi.route)) {
        g_uwifi.present = false;
        g_wifiDrv->detach();
        for (int j = 0; j < NET_RXN; ++j) g_uwifi.rxPosted[j] = false;
        releaseDev(g_wifiDev);
        klog::f("usb: Wi-Fi за хабом снят\n");
    }
    btBehind(hb.hc, hb.rootPort, droute, mask);
    if (g_unet.present && g_unet.route && behind(g_unet.hc, g_unet.rootPort, g_unet.route)) {
        g_unet.present = false;
        g_unet.nif.link = false;
        net::removeIf(&g_unet.nif);
    }
}

void dropDevicesOnPort(int port) {
    sumGone(g_curHc, port, 0, 0);
    for (int pass = 0; pass < 2; ++pass)
        for (int i = g_ndev - 1; i >= 0; --i) {
            Dev& d = g_dev[i];
            if (d.hc == g_curHc && d.rootPort == port && d.secondary == (pass == 0)) removeDev(i);
        }
    for (auto& x : g_hub) if (x.used && x.hc == g_curHc && x.rootPort == port) {
        releaseDev(x.dev);
        x = Hub{};
    }
    if (g_uwifi.present && g_uwifi.hc == g_curHc && g_uwifi.rootPort == port) {
        g_uwifi.present = false;
        g_wifiDrv->detach();
        for (int j = 0; j < NET_RXN; ++j) g_uwifi.rxPosted[j] = false;
        releaseDev(g_wifiDev);
    }
    if (g_unet.present && g_unet.hc == g_curHc && g_unet.rootPort == port) {
        g_unet.present = false;
        g_unet.nif.link = false;
        net::removeIf(&g_unet.nif);
    }
    for (auto& m : g_msc) if (m.present && m.hc == g_curHc && m.rootPort == port) {
        m.present = false;
        pushHot(3, false);
    }
    micDrop(port);
    uaDrop(port);
    camDrop(port);
    btDrop(port);
}

void scanRoots() {
    for (int p = 1; p <= g_maxPorts; ++p) {
        u64 psoff = 0x400 + (u64)(p - 1) * 0x10;
        u32 sc = rd(g_op, psoff);

        if (sc & 0x00FE0000u) wr(g_op, psoff, (sc & 0x0E00C3E0) | (sc & 0x00FE0000u));

        // После тёплой перезагрузки связь USB3 иногда залипает: устройство
        // воткнуто, а порт молчит (PLS 6 - неактивна, 10 - режим проверки).
        // Такой порт будим тёплым сбросом, иначе флешки просто не видно.
        u32 pls = (sc >> 5) & 0xF;
        if (!(sc & 1) && (pls == 6 || pls == 10) && g_portTries[p] < 5) {
            ++g_portTries[p];
            dputs("порт "); dnum(p); dputs(": связь залипла, PLS "); dnum(pls); dputs(", тёплый сброс\n");
            wr(g_op, psoff, (sc & 0x0E00C3E0) | (1u << 31));
            for (int i = 0; i < 150; ++i) { if (rd(g_op, psoff) & 1) break; msleep(2); }
            sc = rd(g_op, psoff);
            wr(g_op, psoff, (sc & 0x0E00C3E0) | (sc & 0x00FE0000u));
            sc = rd(g_op, psoff);
            if (sc & 1) { dputs("порт "); dnum(p); dputs(": ожил\n"); g_portTries[p] = 0; }
        }

        bool conn = sc & 1;
        if (conn && !g_portDone[p] && g_portTries[p] < 5) {
            g_portDone[p] = true;
            if (g_ndev < MAX_DEV) {
                int before = g_ndev;
                g_enumError = false;
                setupPort(p, g_portTries[p] > 0);

                if (g_enumError) { g_portDone[p] = false; ++g_portTries[p]; dputs("  повторю позже\n"); }
                else g_portTries[p] = 0;
                for (int i = before; i < g_ndev; ++i) pushHot(g_dev[i].type == 3 ? HOT_TOUCH : g_dev[i].type, true);
                for (auto& m : g_msc) if (m.present && m.hc == g_curHc && m.rootPort == p && !m.announced) {
                    m.announced = true;
                    pushHot(3, true);
                }
            }
        } else if (!conn && g_portDone[p]) {
            g_portDone[p] = false;
            dropDevicesOnPort(p);
        }
        if (!conn) g_portTries[p] = 0;
    }
}

// Порты хабов текущего контроллера: новые устройства и отключённые.
void rescanHubs() {
    for (auto& x : g_hub) {
        if (!x.used || x.hc != g_curHc) continue;
        u64 now = pit::ticks();
        if (now < x.quietUntil) continue;
        bool answered = true;
        for (int p = 1; p <= x.nports && x.used; ++p) {
            int before = g_ndev;
            // Не ответил один порт - не ответят и остальные: хаб целиком занят или завис.
            if (!hubPort(x, p)) { answered = false; break; }
            for (int i = before; i < g_ndev; ++i) pushHot(g_dev[i].type == 3 ? HOT_TOUCH : g_dev[i].type, true);
        }
        if (answered) { x.failStreak = 0; x.quietUntil = 0; continue; }
        if (x.failStreak < 6) ++x.failStreak;
        // Два прохода подряд без ответа: всё, что за хабом, недоступно. Снимаем, чтобы поток USB
        // не ждал таймаутов от его устройств; оживёт хаб - порты заведутся заново.
        if (x.failStreak == 2 && x.live) {
            klog::f("usb: хаб (корень %d) молчит, снимаю устройства за ним\n", x.rootPort);
            for (int p = 1; p <= x.nports && p < 16; ++p)
                if (x.live & (1u << p)) { dropBehindHub(x, p); x.live &= (u16)~(1u << p); x.tries[p] = 0; }
        }
        u64 hz = pit::hz() ? pit::hz() : 100;
        x.quietUntil = now + hz * (1u << x.failStreak);   // 2, 4 ... 64 с
        if (x.failStreak == 3) klog::f("usb: хаб (корень %d) не отвечает, опрашиваю его реже\n", x.rootPort);
    }
    // Флешка, воткнутая в хаб на ходу: объявить, как у корневых портов.
    for (auto& m : g_msc) if (m.present && m.hc == g_curHc && m.route && !m.announced) {
        m.announced = true;
        pushHot(3, true);
    }
}

void routeIntelPorts(const pci::Device& pc) {
    if (pc.vendor != 0x8086) return;
    // Раньше тут был список известных чипсетов, но попасть в него обязаны все
    // Intel xHCI: без переключения порты остаются за EHCI и флешки не видно.
    u32 usb3 = pci::read32(pc.bus, pc.slot, pc.func, 0xDC);
    u32 was3 = pci::read32(pc.bus, pc.slot, pc.func, 0xD8);
    pci::write32(pc.bus, pc.slot, pc.func, 0xD8, usb3);
    u32 usb2 = pci::read32(pc.bus, pc.slot, pc.func, 0xD4);
    u32 was2 = pci::read32(pc.bus, pc.slot, pc.func, 0xD0);
    pci::write32(pc.bus, pc.slot, pc.func, 0xD0, usb2);
    dputs("Intel: порты от EHCI, USB2 "); dnum(was2 & 0x7FFF); dputs("->"); dnum(usb2 & 0x7FFF);
    dputs(", USB3 "); dnum(was3 & 0x3F); dputs("->"); dnum(usb3 & 0x3F); dputc('\n');
    klog::f("xhci: Intel %04x:%04x, порты USB2 %x->%x (маска %x), USB3 %x->%x (маска %x)\n",
            pc.vendor, pc.device, was2, pci::read32(pc.bus, pc.slot, pc.func, 0xD0), usb2,
            was3, pci::read32(pc.bus, pc.slot, pc.func, 0xD8), usb3);
}

bool initOne(const pci::Device& pc, int idx) {
    g_curHc = idx;
    for (int p = 0; p < 256; ++p) { g_portDone[p] = false; g_portTries[p] = 0; }
    pci::enableBusMaster(pc);
    routeIntelPorts(pc);
    u64 bar = pci::bar(pc, 0);
    if (!bar) return false;
    g_cap = reinterpret_cast<volatile u8*>(vmm::mapMmio(bar, 0x10000));
    stageAt(1);

    u8 capLen = rd(g_cap, 0) & 0xFF;
    u32 hcs1 = rd(g_cap, 0x04);
    u32 hcc1 = rd(g_cap, 0x10);
    g_maxPorts = (hcs1 >> 24) & 0xFF;
    g_ctxSize = (hcc1 & (1u << 2)) ? 64 : 32;
    g_dma64 = (hcc1 & 1u) != 0;
    klog::f("xhci: HCCPARAMS %08x, портов %d, контекст %d, адреса %s\n",
            hcc1, g_maxPorts, g_ctxSize, g_dma64 ? "64-битные" : "только 32-битные");
    g_op = g_cap + capLen;
    g_rt = g_cap + (rd(g_cap, 0x18) & ~0x1Fu);
    g_db = reinterpret_cast<volatile u32*>(g_cap + (rd(g_cap, 0x14) & ~0x3u));

    biosHandoff();
    stageAt(2);

    wr(g_op, 0x00, rd(g_op, 0x00) & ~1u);
    for (int i = 0; i < 100; ++i) { if (rd(g_op, 0x04) & 1) break; msleep(2); }
    wr(g_op, 0x00, rd(g_op, 0x00) | (1u << 1));
    for (int i = 0; i < 200; ++i) { if (!(rd(g_op, 0x00) & (1u << 1)) && !(rd(g_op, 0x04) & (1u << 11))) break; msleep(2); }

    int maxSlots = hcs1 & 0xFF;
    wr(g_op, 0x38, maxSlots);

    g_dcbaa = reinterpret_cast<u64*>(dma());

    u32 hcs2 = rd(g_cap, 0x08);
    int spb = ((hcs2 >> 27) & 0x1F) | (((hcs2 >> 21) & 0x1F) << 5);
    if (spb > 0) {
        u64* arr = reinterpret_cast<u64*>(dma());
        for (int i = 0; i < spb && i < 512; ++i) arr[i] = pmm::allocBelow(0x100000000ull);
        g_dcbaa[0] = virt2phys(arr);
    }
    wr64(g_op, 0x30, virt2phys(g_dcbaa));

    ringInit(g_cmd);
    wr64(g_op, 0x18, g_cmd.phys | 1);

    void* ev = dma(); g_evt = reinterpret_cast<Trb*>(ev); g_evtPhys = virt2phys(ev);
    g_evtDeq = 0; g_evtCcs = 1;
    u64* erst = reinterpret_cast<u64*>(dma());
    erst[0] = g_evtPhys; erst[1] = EVT_RING;
    wr(g_rt, 0x20 + 0x08, 1);
    wr64(g_rt, 0x20 + 0x18, g_evtPhys);
    wr64(g_rt, 0x20 + 0x10, virt2phys(erst));
    wr(g_rt, 0x20 + 0x00, 0x2);

    wr(g_op, 0x00, rd(g_op, 0x00) | 1u | (1u << 2));
    stageAt(3);
    msleep(100);

    dputs("портов всего: "); dnum((u64)g_maxPorts); dputc('\n');
    dputs("--- скан портов ---\n");
    scanRoots();
    dputs("--- скан завершён ---\n");

    // Накопителя нет, а устройства на портах есть: пробуем порты ещё раз.
    // Бывает, что первая попытка срывается из-за соседа на шине.
    bool anyDisk = false;
    for (auto& m : g_msc) if (m.present && m.hc == idx) anyDisk = true;
    if (!anyDisk) {
        dputs("--- накопителя нет, второй заход ---\n");
        for (int p = 1; p <= g_maxPorts; ++p) {
            u32 sc = rd(g_op, 0x400 + (u64)(p - 1) * 0x10);
            if (!(sc & 1)) continue;
            bool busy = false;
            for (int i = 0; i < g_ndev; ++i) if (g_dev[i].hc == idx && g_dev[i].rootPort == p) busy = true;
            // Гарнитура и модем тоже заняты: сброс порта выключил бы их посреди работы.
            if (uaOnPort(idx, p)) busy = true;
            if (g_unet.present && g_unet.hc == idx && g_unet.rootPort == p) busy = true;
            if (g_uwifi.present && g_uwifi.hc == idx && g_uwifi.rootPort == p) busy = true;
            if (busy) continue;
            g_portDone[p] = false; g_portTries[p] = 0;
        }
        // Подключённых и незанятых портов нет: ждать и обходить второй раз нечего.
        bool again = false;
        for (int p = 1; p <= g_maxPorts; ++p)
            if ((rd(g_op, 0x400 + (u64)(p - 1) * 0x10) & 1) && !g_portDone[p]) again = true;
        if (again) { msleep(200); scanRoots(); }
    }

    // Короткая сводка в журнал ядра: по ней видно, почему флешки нет.
    for (int p = 1; p <= g_maxPorts; ++p) {
        u32 sc = rd(g_op, 0x400 + (u64)(p - 1) * 0x10);
        u32 pls = (sc >> 5) & 0xF;
        if (!(sc & 1) && (pls == 5 || pls == 0)) continue;
        klog::f("xhci: порт %d: связь %d, включён %d, PLS %u, скорость %u\n",
                p, (int)(sc & 1), (int)((sc >> 1) & 1), pls, (sc >> 10) & 0xF);
    }
    saveHc(idx);
    return true;
}

int g_legacyHc = 0;

bool init() {
    dputs("USB: ищу контроллеры xHCI...\n");
    klog::f("xhci: ищу контроллеры\n");
    // Заодно считаем контроллеры постарше: своего драйвера для них нет, и
    // если флешка воткнута в их порт, система её просто не увидит.
    {
        pci::Device old[8];
        int ehci = pci::findAll(0x0C, 0x03, 0x20, old, 8);
        int uhci = pci::findAll(0x0C, 0x03, 0x00, old, 8);
        int ohci = pci::findAll(0x0C, 0x03, 0x10, old, 8);
        g_legacyHc = ehci + uhci + ohci;
        if (ehci || uhci || ohci)
            klog::f("xhci: в машине ещё контроллеры USB 2.0: EHCI %d, UHCI %d, OHCI %d (их порты нам не видны)\n",
                    ehci, uhci, ohci);
    }
    pci::Device pcs[MAXHC];
    int n = pci::findAll(0x0C, 0x03, 0x30, pcs, MAXHC);
    if (n == 0) { dputs("xHCI НЕ найден\n"); klog::f("xhci: контроллеров xHCI нет\n"); return false; }
    dputs("xHCI контроллеров: "); dnum((u64)n); dputc('\n');
    for (int c = 0; c < n; ++c) {
        int idx = g_nhc;
        dputs("=== контроллер "); dnum(idx); dputs(" ["); dhex(pcs[c].vendor >> 8); dhex(pcs[c].vendor & 0xFF);
        dputc(':'); dhex(pcs[c].device >> 8); dhex(pcs[c].device & 0xFF); dputs("] ===\n");
        if (initOne(pcs[c], idx)) g_nhc++;
    }
    int disks = 0;
    for (auto& m : g_msc) if (m.present) ++disks;
    klog::f("xhci: контроллеров %d, устройств %d, накопителей %d\n", g_nhc, g_ndev, disks);
    return g_ndev > 0;
}

volatile int g_mainXfer = 0;

void handleXfer(int c, const Trb& ev, int cc) {
    g_lastCC = cc;
    g_mainXfer = g_mainXfer + 1;
    if (uaEvent(c, ev, cc)) return;
    if (micEvent(c, ev, cc) || camEvent(c, ev, cc) || btEvent(c, ev, cc)) return;
    u64 trbPhys = ev.param;
    UsbNet* nets[] = { &g_unet, &g_uwifi };
    for (auto* u : nets) if (u->present && c == u->hc)
        for (int k = 0; k < NET_RXN; ++k)
            if (u->rxPosted[k] && trbPhys == u->rxTrb[k]) { netRxDone(*u, ev, cc); return; }

    for (int i = 0; i < g_ndev; ++i) {
        Dev& d = g_dev[i];
        if (d.hc != c) continue;
        u64 lo = d.intRing.phys, hi = lo + (u64)RING * sizeof(Trb);
        if (trbPhys < lo || trbPhys >= hi) continue;

        if (cc != 1 && cc != 13) { ++d.errCount; d.errCC = cc; }
        if ((cc == 1 || cc == 13) && d.input) {
            g_reports = g_reports + 1;
            d.reportCount = d.reportCount + 1;
            d.resetTries = 0;   // точка снова живая: следующий сбой тоже можно поднять
            d.lastReportTick = pit::ticks();
            const u8* r = d.report;
            // Сколько байт пришло на самом деле: в событии лежит недобор.
            u32 left = ev.status & 0xFFFFFF;
            int got = d.reportLen - (int)(left <= (u32)d.reportLen ? left : 0);
            if (got <= 0) got = d.reportLen;
            d.idsSeen[r[0] >> 5] |= 1u << (r[0] & 31);
            d.lastGot = got;
            // Мышиный режим той же рамки, пока пальцы идут через сенсор: не двоим.
            bool dup = false;
            if (d.secondary && d.type != 1) {
                u64 hz = pit::hz() ? pit::hz() : 100;
                for (int k = 0; k < g_ndev; ++k) {
                    const Dev& o = g_dev[k];
                    if (&o != &d && o.used && o.slot == d.slot && o.hc == d.hc && o.type == 3 && !o.secondary &&
                        o.lastReportTick && pit::ticks() - o.lastReportTick < hz / 3) dup = true;
                }
            }
            if (dup) {
                ringPush(d.intRing, d.reportPhys, d.reportLen, (1u << 10) | (1u << 5) | (1u << 2));
                ringDoorbell(d.slot, d.epDci);
                return;
            }
            if (d.type == 3) touchReport(d, r, got);
            else if (d.byMap) hidinput::deliver(d.in, r, got, d.usbKeyPrevious, d.media);
            else if (d.type == 1) keyboard::usbReport(r, d.usbKeyPrevious);
            else mouse::injectRel((i8)r[1], (i8)r[2], got > 3 ? (i32)(i8)r[3] : 0, r[0] & 1, r[0] & 2, r[0] & 4);
        }

        ringPush(d.intRing, d.reportPhys, d.reportLen, (1u << 10) | (1u << 5) | (1u << 2));
        ringDoorbell(d.slot, d.epDci);
        return;
    }
    g_lastUnmatched = g_lastUnmatched + 1;
}
}

namespace {
struct Out {
    char* b; int cap; int n = 0;
    void s(const char* t) { int k = t ? utf8Fit(t, cap - 1 - n) : 0; while (k-- > 0) b[n++] = *t++; b[n] = 0; }
    void pad(int col) { while (n < cap - 1 && lineLen() < col) b[n++] = ' '; b[n] = 0; }
    int lineLen() const {
        // Ширина в символах (UTF-8): считаем только первые байты.
        int k = n, w = 0;
        while (k > 0 && b[k - 1] != '\n') { --k; if ((b[k] & 0xC0) != 0x80) ++w; }
        return w;
    }
};
const char* speedName(int sp) {
    switch (sp) { case 1: return "12M"; case 2: return "1.5M"; case 3: return "480M"; case 4: return "5G"; case 5: return "10G"; default: return "-"; }
}
void routeText(Line& l, u32 route) {
    if (!route) { l.s("-"); return; }
    bool first = true;
    for (int k = 0; k < 5; ++k) {
        u32 port = (route >> (4 * k)) & 0xF;
        if (!port) break;
        if (!first) l.s(".");
        l.u(port); first = false;
    }
}
}

// Сводка на одну страницу: все устройства, что с ними сделали, и что приходит от ввода.
int summary(char* buf, int cap) {
    if (!buf || cap <= 0) return 0;
    Out o{ buf, cap };
    buf[0] = 0;
    {
        Line l; l.s("Сводка USB: контроллеров ").u((u64)g_nhc).s(", устройств ввода ").u((u64)g_ndev)
            .s(", хабов ").u((u64)hubCount()).s("\n");
        o.s(l.b);
    }
    o.s("хк ур корень путь  скор  VID:PID   классы            итог\n");
    for (int i = 0; i < MAX_SUM; ++i) {
        const SumRow& r = g_sum[i];
        if (!r.used) continue;
        Line l;
        l.u(r.hc); o.s(l.b); o.pad(3);
        l = Line(); l.u(r.tier); o.s(l.b); o.pad(6);
        l = Line(); l.u(r.rootPort); o.s(l.b); o.pad(13);
        l = Line(); routeText(l, r.route); o.s(l.b); o.pad(19);
        o.s(speedName(r.speed)); o.pad(25);
        l = Line(); if (r.vid || r.pid) l.x(r.vid, 4).s(":").x(r.pid, 4); else l.s("?"); o.s(l.b); o.pad(35);
        o.s(r.cls[0] ? r.cls : "-"); o.pad(53);
        o.s(r.what); o.s("\n");
    }
    o.s("\nВвод сейчас:\n");
    if (!g_ndev) o.s("  нет ни одного устройства ввода\n");
    for (int i = 0; i < g_ndev; ++i) {
        const Dev& d = g_dev[i];
        Line l;
        l.s("  ").s(d.type == 1 ? "клавиатура" : d.type == 2 ? "мышь" : d.touch.touch ? "сенсор" : "абс.указатель")
         .s(" ").x(d.vid, 4).s(":").x(d.pid, 4).s(" иф ").u((u64)d.ifNum).s(", отчётов ").u((u64)d.reportCount);
        if (d.errCount) l.s(", ошибок ").u((u64)d.errCount).s(" (код ").u((u64)d.errCC).s(")");
        l.s(", ID:");
        int shown = 0;
        for (int id = 0; id < 256 && shown < 8; ++id)
            if (d.idsSeen[id >> 5] & (1u << (id & 31))) { l.s(" ").u((u64)id); ++shown; }
        if (!shown) l.s(" -");
        o.s(l.b); o.s("\n");
        if (d.type == 3) {
            Line t;
            t.s("    пути: пальцы ").u(d.srcCount[1]).s(", запасной ").u(d.srcCount[2]).s(", перо ").u(d.srcCount[3])
             .s(", мышь ").u(d.srcCount[4]).s(", чужие ").u(d.srcCount[0]);
            t.s(d.mode == 1 ? "; режим принят" : d.mode == 2 ? "; режим НЕ принят" : "; без режима");
            o.s(t.b); o.s("\n");
        }
        if (d.reportCount && d.report) {
            Line b;
            b.s("    последний (").u((u64)d.lastGot).s(" б):");
            int show = d.lastGot < 16 ? d.lastGot : 16;
            for (int k = 0; k < show; ++k) { b.s(" ").x(d.report[k], 2); }
            o.s(b.b); o.s("\n");
        }
    }
    bool disk = false;
    for (int i = 0; i < MAX_MSC; ++i) if (g_msc[i].present) {
        if (!disk) { o.s("\nНакопители:\n"); disk = true; }
        Line l;
        l.s("  ").s(g_msc[i].vendor).s(" ").s(g_msc[i].product).s(", ").u(g_msc[i].blocks / 2048).s(" МБ, корень ")
         .u((u64)g_msc[i].rootPort);
        o.s(l.b); o.s("\n");
    }
    if (!disk) o.s("\nНакопителей нет.\n");
    return o.n;
}

// Попадалось ли устройство этого производителя (даже если завести его не вышло).
bool seenVendor(u16 vid) {
    for (const SumRow& r : g_sum) if (r.used && r.vid == vid) return true;
    return false;
}

int devices() { return g_ndev; }
int deviceType(int i) { return (i >= 0 && i < g_ndev) ? g_dev[i].type : 0; }
int stage() { return g_stage; }
int cfgLen() { return g_cfgTotal; }
const char* dbgText() { return g_log; }
int reports() { return g_reports; }
int anyEvents() { return g_anyEvents; }
int evType(int t) { return (t >= 0 && t < 64) ? (int)g_evType[t] : 0; }
int lastCC() { return g_lastCC; }
int unmatched() { return g_lastUnmatched; }
int devSlot(int i) { return (i >= 0 && i < g_ndev) ? g_dev[i].slot : 0; }
int devDci(int i)  { return (i >= 0 && i < g_ndev) ? g_dev[i].epDci : 0; }

int devEpState(int i) {
    if (i < 0 || i >= g_ndev || !g_dev[i].devctx) return -1;
    int cs = g_hc[g_dev[i].hc].ctxSize;
    u32* ep = reinterpret_cast<u32*>(g_dev[i].devctx + cs * g_dev[i].epDci);
    return ep[0] & 0x7;
}

int devReportByte(int i, int b) {
    if (i < 0 || i >= g_ndev || !g_dev[i].report || b < 0 || b >= g_dev[i].reportLen) return 0;
    return g_dev[i].report[b];
}
int devReportLen(int i) { return (i >= 0 && i < g_ndev) ? g_dev[i].reportLen : 0; }
int devInput(int i) { return (i >= 0 && i < g_ndev) ? (g_dev[i].input ? 1 : 0) : 0; }
int devHc(int i) { return (i >= 0 && i < g_ndev) ? g_dev[i].hc : 0; }
int devReports(int i) { return (i >= 0 && i < g_ndev) ? g_dev[i].reportCount : 0; }
int devIfNum(int i) { return (i >= 0 && i < g_ndev) ? g_dev[i].ifNum : -1; }
bool devSecondary(int i) { return i >= 0 && i < g_ndev && g_dev[i].secondary; }
int devTouchInfo(int i, int& contacts, int& pens, int& reportId, bool& absPointer) {
    if (i < 0 || i >= g_ndev || g_dev[i].type != 3) return 0;
    const hidtouch::Layout& l = g_dev[i].touch;
    contacts = l.contacts; pens = l.npens; reportId = l.reportId; absPointer = l.absPointer;
    return 1;
}
int devVidPid(int i, u16& vid, u16& pid) {
    if (i < 0 || i >= g_ndev) return 0;
    vid = g_dev[i].vid; pid = g_dev[i].pid;
    return 1;
}
int devMode(int i) { return (i >= 0 && i < g_ndev) ? g_dev[i].mode : 0; }
int devRootPort(int i, u32& route) {
    if (i < 0 || i >= g_ndev) return 0;
    route = g_dev[i].route;
    return g_dev[i].rootPort;
}
int hubCount() { int n = 0; for (auto& x : g_hub) n += x.used; return n; }
bool hubInfo(int i, u16& vid, u16& pid, int& rootPort, u32& route, int& tier, int& nports, u16& live) {
    for (auto& x : g_hub) {
        if (!x.used || i-- > 0) continue;
        vid = x.dev.vid; pid = x.dev.pid; rootPort = x.rootPort; route = x.route;
        tier = x.tier; nports = x.nports; live = x.live;
        return true;
    }
    return false;
}
bool hubSs(int i) {
    for (auto& x : g_hub) { if (!x.used || i-- > 0) continue; return x.ss; }
    return false;
}
int hubDeadPorts(int i) {
    for (auto& x : g_hub) {
        if (!x.used || i-- > 0) continue;
        int n = 0;
        for (int p = 1; p <= x.nports && p < 16; ++p) if (x.statusFails[p]) ++n;
        return n;
    }
    return 0;
}
// Строки сводки с отказом: где висит устройство и на чём оборвалось. Число строк.
int failures(char* buf, int cap) {
    if (!buf || cap <= 0) return 0;
    Out o{ buf, cap };
    buf[0] = 0;
    int n = 0;
    static const char FAIL[] = "ОТКАЗ";
    for (int i = 0; i < MAX_SUM; ++i) {
        const SumRow& r = g_sum[i];
        if (!r.used || strncmp(r.what, FAIL, sizeof(FAIL) - 1) != 0) continue;
        Line l;
        l.s("  корень ").u(r.rootPort).s(", путь ").x(r.route, 5).s(", ур ").u(r.tier);
        if (r.vid || r.pid) l.s(", ").x(r.vid, 4).s(":").x(r.pid, 4);
        l.s(": ").s(r.what).s("\n");
        o.s(l.b);
        ++n;
    }
    return n;
}
int hidDescCount() { return g_nHidDesc; }
const u8* hidDesc(int i, u16& vid, u16& pid, int& ifNo, int& len) {
    if (i < 0 || i >= g_nHidDesc) return nullptr;
    vid = g_hidDesc[i].vid; pid = g_hidDesc[i].pid; ifNo = g_hidDesc[i].ifNo; len = g_hidDesc[i].len;
    return g_hidDesc[i].data;
}

int mainXfer() { return g_mainXfer; }

int pollEvent(Trb* out) {
    for (;;) {
        Trb* e = &g_evt[g_evtDeq];
        if ((e->control & 1) != g_evtCcs) return -1;
        Trb cur = *e;
        g_anyEvents = g_anyEvents + 1;
        if (++g_evtDeq == EVT_RING) { g_evtDeq = 0; g_evtCcs ^= 1; }
        wr64(g_rt, 0x20 + 0x18, (g_evtPhys + (u64)g_evtDeq * sizeof(Trb)) | (1u << 3));
        int type = (cur.control >> 10) & 0x3F;
        g_evType[type & 63] = g_evType[type & 63] + 1;
        if (type == 32) { *out = cur; return (cur.status >> 24) & 0xFF; }
    }
}

void resetEp(Dev& d) {
    Trb ev;
    ringPush(g_cmd, 0, 0, (14u << 10) | ((u32)d.epDci << 16) | ((u32)d.slot << 24));
    ringDoorbell(0, 0);
    waitEvent(&ev, 200, 33);
    u64 deq = d.intRing.phys + (u64)d.intRing.enq * sizeof(Trb);
    ringPush(g_cmd, deq | d.intRing.cycle, 0, (16u << 10) | ((u32)d.epDci << 16) | ((u32)d.slot << 24));
    ringDoorbell(0, 0);
    waitEvent(&ev, 200, 33);
    ringPush(d.intRing, d.reportPhys, d.reportLen, (1u << 10) | (1u << 5) | (1u << 2));
    ringDoorbell(d.slot, d.epDci);
}

// Запись на флешку легко занимает сотни миллисекунд, и всё это время я стоял на
// кольце событий контроллера флешки. У Ryzen контроллеров несколько: мышь сидит на
// другом, её события никто не забирал, и пока шёл снимок, мышь просто умирала,
// а вся система при этом жила. Поэтому в ожидании обхожу и соседей.
void pumpOtherHcs(int cur) {
    if (g_nhc < 2) return;
    saveHc(cur);
    for (int c = 0; c < g_nhc; ++c) {
        if (c == cur) continue;
        loadHc(c);
        Trb ev;
        for (int guard = 0; guard < 16; ++guard) {
            int cc = pollEvent(&ev);
            if (cc < 0) break;
            handleXfer(c, ev, cc);
        }
        saveHc(c);
    }
    loadHc(cur);
}

// Данные одним TD: TRB не пересекает границу 64 КБ, у всех ISP (короткий пакет даёт
// событие), у последнего IOC. Возвращает адреса первого и последнего TRB.
void pushData(Ring& ring, u64 phys, u32 len, u32 mps, u64& firstTrb, u64& lastTrb) {
    firstTrb = 0;
    do {
        u32 room = 0x10000u - (u32)(phys & 0xFFFF);
        u32 n = len < room ? len : room;
        u32 left = len - n;
        u32 tdSize = mps ? (left + mps - 1) / mps : 0;
        if (tdSize > 31) tdSize = 31;
        u32 ctl = (1u << 10) | (1u << 2) | (left ? (1u << 4) : (1u << 5));
        lastTrb = ringPush(ring, phys, n | (tdSize << 17), ctl);
        if (!firstTrb) firstTrb = lastTrb;
        phys += n; len = left;
    } while (len);
}

// Событие про наш TD: на любой его TRB (короткий пакет приходит не на последний).
bool ourTrb(const Ring& ring, u64 first, u64 last, u64 p) {
    if (p < ring.phys || p >= ring.phys + (u64)RING * sizeof(Trb)) return false;   // чужое кольцо
    if (first <= last) return p >= first && p <= last;
    return p >= first || p <= last;      // цепочка перешла через звено кольца
}

DiskStats g_disk{};

// Кольцо событий контроллера разбирает только поток USB. Если сюда пришёл другой поток -
// пишем один раз, кто: это и есть кража событий.
void checkOwner(const char* where) {
    static int told = 0;
    int cur = sched::current();
    if (g_ownerTid < 0 || cur == g_ownerTid || told >= 4) return;
    ++told;
    klog::f("usb: %s из чужого потока %d (%s), хозяин %d\n", where, cur, sched::currentName(), g_ownerTid);
}

int bulkXferRaw(int hc, int slot, Ring& ring, int dci, u64 dataPhys, u32 len, u32 mps = 0) {
    checkOwner("пересылка");
    u64 firstTrb, trb;
    pushData(ring, dataPhys, len, mps, firstTrb, trb);
    ringDoorbell(slot, dci);
    u64 hz = pit::hz() ? pit::hz() : 100, t0 = pit::ticks(), lim = (5000 * hz) / 1000 + 1;
    u64 lastBeat = t0;
    u32 spins = 0;
    for (;;) {
        Trb* e = &g_evt[g_evtDeq];
        if ((e->control & 1) == g_evtCcs) {
            Trb cur = *e;
            g_anyEvents = g_anyEvents + 1;
            if (++g_evtDeq == EVT_RING) { g_evtDeq = 0; g_evtCcs ^= 1; }
            wr64(g_rt, 0x20 + 0x18, (g_evtPhys + (u64)g_evtDeq * sizeof(Trb)) | (1u << 3));
            int type = (cur.control >> 10) & 0x3F;
            g_evType[type & 63] = g_evType[type & 63] + 1;
            if (type == 32) {
                int cc = (cur.status >> 24) & 0xFF;
                if (ourTrb(ring, firstTrb, trb, cur.param)) return cc;
                handleXfer(hc, cur, cc);
            }
            continue;
        }
        u64 now = pit::ticks();
        if (now - t0 > lim) {
            ++g_disk.timeouts;
            // Подробно о первых потерях: что в кольце, что видел контроллер, в каком состоянии
            // канал. По этому видно, пересылка не ушла, застряла в устройстве или её событие
            // съели.
            if (g_disk.timeouts <= 6) {
                const Trb* first = reinterpret_cast<const Trb*>(ring.trb) + ((firstTrb - ring.phys) / sizeof(Trb));
                u32 usbsts = rd(g_op, 0x04);
                u64 erdp = (u64)rd(g_rt, 0x38) | ((u64)rd(g_rt, 0x3C) << 32);
                u32 epState = 0xFF;
                for (int k = 0; k < MAX_MSC; ++k)
                    if (g_mscDev[k].slot == slot && g_mscDev[k].hc == hc && g_mscDev[k].devctx)
                        epState = reinterpret_cast<u32*>(g_mscDev[k].devctx + g_ctxSize * dci)[0] & 7;
                klog::f("usb: таймаут #%llu: hc %d слот %d dci %d длина %u, TRB ctl %x цикл кольца %d, "
                        "канал %u, USBSTS %x, ERDP %llx, deq %d ccs %d, событий всего %llu, поток %d\n",
                        g_disk.timeouts, hc, slot, dci, len, first->control, ring.cycle, epState, usbsts,
                        erdp, g_evtDeq, g_evtCcs, (u64)g_anyEvents, sched::current());
            }
            return -1;
        }
        // Коротко крутимся, потом спим до тика: ядро свободно интерфейсу и не греется.
        // Раз в тик забираем события других контроллеров (мышь не должна ждать флешку).
        if (spins < SPIN_BEFORE_SLEEP || !mayNap()) { ++spins; asm volatile("pause"); continue; }
        if (now != lastBeat) { lastBeat = now; pumpOtherHcs(hc); }
        sched::nap(1);
    }
}

Dev& mscDev(Msc& m) { return g_mscDev[&m - g_msc]; }

void clearBulk(Msc& m, Ring& ring, int dci, u8 epAddr) {
    Dev& d = mscDev(m);
    Trb ev;
    u32 state = reinterpret_cast<u32*>(d.devctx + g_ctxSize * dci)[0] & 0x7;
    if (state == 2 || state == 4) {
        u64 cp = ringPush(g_cmd, 0, 0, (14u << 10) | ((u32)dci << 16) | ((u32)m.slot << 24));
        ringDoorbell(0, 0);
        waitEvent(&ev, 200, 33, cp);
    } else if (state == 1) {
        u64 cp = ringPush(g_cmd, 0, 0, (15u << 10) | ((u32)dci << 16) | ((u32)m.slot << 24));
        ringDoorbell(0, 0);
        waitEvent(&ev, 200, 33, cp);
    }
    u64 deq = ring.phys + (u64)ring.enq * sizeof(Trb);
    u64 cp = ringPush(g_cmd, deq | ring.cycle, 0, (16u << 10) | ((u32)dci << 16) | ((u32)m.slot << 24));
    ringDoorbell(0, 0);
    waitEvent(&ev, 200, 33, cp);
    control(d, 0x02, 0x01, 0, epAddr, 0, false);
}

void mscReset(Msc& m) {
    control(mscDev(m), 0x21, 0xFF, 0, (u16)m.ifNum, 0, false);
    clearBulk(m, m.inRing, m.inDci, m.inEp);
    clearBulk(m, m.outRing, m.outDci, m.outEp);
}

inline bool xferOk(int cc) { return cc == 1 || cc == 13; }

int bulkXfer(Msc& m, Ring& ring, int dci, u64 dataPhys, u32 len) {
    int cc = bulkXferRaw(m.hc, m.slot, ring, dci, dataPhys, len, m.mps);
    if (cc != 1 && cc != 13) g_disk.lastBadCc = cc;
    return cc;
}

bool botCmd(Msc& m, const u8* cdb, int cdbLen, u32 dataLen, int dirIn) {
    u8* c = m.cbw;
    memset(c, 0, 31);
    u32 tag = m.tag++;
    c[0] = 'U'; c[1] = 'S'; c[2] = 'B'; c[3] = 'C';
    c[4] = (u8)tag; c[5] = (u8)(tag >> 8); c[6] = (u8)(tag >> 16); c[7] = (u8)(tag >> 24);
    c[8] = (u8)dataLen; c[9] = (u8)(dataLen >> 8); c[10] = (u8)(dataLen >> 16); c[11] = (u8)(dataLen >> 24);
    c[12] = dirIn ? 0x80 : 0x00;
    c[13] = 0;
    c[14] = (u8)cdbLen;
    for (int i = 0; i < cdbLen && i < 16; ++i) c[15 + i] = cdb[i];

    if (!xferOk(bulkXfer(m, m.outRing, m.outDci, m.cbwPhys, 31))) { mscReset(m); return false; }
    if (dataLen) {
        int cc = dirIn ? bulkXfer(m, m.inRing, m.inDci, m.dataPhys, dataLen)
                       : bulkXfer(m, m.outRing, m.outDci, m.dataPhys, dataLen);
        if (cc == 6) {
            if (dirIn) clearBulk(m, m.inRing, m.inDci, m.inEp);
            else       clearBulk(m, m.outRing, m.outDci, m.outEp);
        } else if (!xferOk(cc)) { mscReset(m); return false; }
    }
    int cc = bulkXfer(m, m.inRing, m.inDci, m.cswPhys, 13);
    if (cc == 6) {
        clearBulk(m, m.inRing, m.inDci, m.inEp);
        cc = bulkXfer(m, m.inRing, m.inDci, m.cswPhys, 13);
    }
    if (!xferOk(cc)) { mscReset(m); return false; }
    u8* s = m.csw;
    if (s[0] != 'U' || s[1] != 'S' || s[2] != 'B' || s[3] != 'S') { mscReset(m); return false; }
    u32 rtag = s[4] | (s[5] << 8) | (s[6] << 16) | ((u32)s[7] << 24);
    if (rtag != tag) { mscReset(m); return false; }
    if (s[12] == 2) { mscReset(m); return false; }
    return s[12] == 0;
}

int scsiRequestSense(Msc& m) {
    u8 cdb[6] = { 0x03, 0, 0, 0, 18, 0 };
    if (!botCmd(m, cdb, 6, 18, 1)) return -1;
    return m.data[2] & 0x0F;
}

bool scsiTestUnitReady(Msc& m) { u8 cdb[6] = {0, 0, 0, 0, 0, 0}; return botCmd(m, cdb, 6, 0, 1); }

bool scsiInquiry(Msc& m) {
    u8 cdb[6] = { 0x12, 0, 0, 0, 36, 0 };
    if (!botCmd(m, cdb, 6, 36, 1)) return false;
    auto trim = [](char* d, const u8* s, int n) {
        int k = 0; for (int i = 0; i < n; ++i) d[k++] = (s[i] >= 32 && s[i] < 127) ? (char)s[i] : ' ';
        while (k && d[k - 1] == ' ') --k;
        d[k] = 0;
    };
    trim(m.vendor, m.data + 8, 8);
    trim(m.product, m.data + 16, 16);
    return true;
}

bool scsiReadCapacity(Msc& m) {
    u8 cdb[10] = {0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    if (!botCmd(m, cdb, 10, 8, 1)) return false;
    u8* r = m.data;
    u32 lastLba = ((u32)r[0] << 24) | ((u32)r[1] << 16) | ((u32)r[2] << 8) | r[3];
    u32 bs = ((u32)r[4] << 24) | ((u32)r[5] << 16) | ((u32)r[6] << 8) | r[7];
    m.blocks = (u64)lastLba + 1;
    m.blockSize = bs ? bs : 512;
    return true;
}

bool scsiRW(Msc& m, u32 lba, u32 n, bool write) {
    u8 op = write ? 0x2A : 0x28;
    u8 cdb[10] = { op, 0, (u8)(lba >> 24), (u8)(lba >> 16), (u8)(lba >> 8), (u8)lba,
                   0, (u8)(n >> 8), (u8)n, 0 };
    return botCmd(m, cdb, 10, n * 512, write ? 0 : 1);
}

bool usbTransfer(int dev, u32 lba, u8* buf, u32 count, bool write) {
    if (dev < 0 || dev >= MAX_MSC) return false;
    Msc& m = g_msc[dev];
    if (!m.present || m.blockSize != 512) return false;
    loadHc(m.hc);
    u64 hz = pit::hz() ? pit::hz() : 100, t0 = pit::ticks();
    ++g_disk.requests;
    auto took = [&]() {
        u64 ms = (pit::ticks() - t0) * 1000 / hz;
        g_disk.totalMs += ms;
        if (ms > g_disk.maxMs) g_disk.maxMs = ms;
    };
    while (count) {
        u32 n = count > m.chunk ? m.chunk : count;
        bool ok = false;

        for (int attempt = 0; attempt < 3 && !ok; ++attempt) {
            if (attempt) { ++g_disk.retries; scsiRequestSense(m); }
            if (write) { memcpy(m.data, buf, n * 512); ok = scsiRW(m, lba, n, true); }
            else { ok = scsiRW(m, lba, n, false); if (ok) memcpy(buf, m.data, n * 512); }
        }
        if (!ok) { ++g_disk.failed; took(); saveHc(m.hc); return false; }
        lba += n; buf += n * 512; count -= n;
    }
    took();
    saveHc(m.hc);
    return true;
}

bool usbRW(int dev, u32 lba, u8* buf, u32 count, bool write) {
    if (dev < 0 || dev >= MAX_MSC || !g_msc[dev].present) return false;
    // Поток USB ещё не встал на место: напрямую можно только загрузке (поток 0, планировщика
    // ещё нет). Остальные ждут его - иначе два потока разбирают одно кольцо событий, и чужое
    // событие о конце пересылки съедается: флешка ждёт таймаут по 5 с.
    if (g_ownerTid < 0 && sched::current() != 0) {
        u64 t0 = pit::ticks(), hz = pit::hz() ? pit::hz() : 100;
        while (g_ownerTid < 0 && pit::ticks() - t0 < 10 * hz) sched::yield();
    }
    if (g_ownerTid < 0 || sched::current() == g_ownerTid) return usbTransfer(dev, lba, buf, count, write);
    u32 spins = 0;
    while (xchg(&g_reqLock, 1)) waitStep(spins);
    g_reqTid = sched::current();
    g_reqDev = dev; g_reqLba = lba; g_reqCount = count; g_reqWrite = write ? 1 : 0; g_reqBuf = buf;
    asm volatile("" ::: "memory");
    g_reqState = 1;
    // Поток USB спит в msleep между опросами: будим сразу, а не к следующему тику.
    sched::wake(g_ownerTid);
    spins = 0;
    while (g_reqState == 1) waitStep(spins);
    bool ok = (g_reqState == 2);
    g_reqState = 0;
    g_reqLock = 0;
    return ok;
}

namespace {
void setupMsc(Dev& d, int rootPort, u32 route, int parentSlot, int parentPort, u32 speed,
              int bulkIn, int bulkInMps, int bulkOut, int bulkOutMps, int ifNum) {
    int idx = -1;
    for (int i = 0; i < MAX_MSC; ++i) if (!g_msc[i].present) { idx = i; break; }
    if (idx < 0) { note("  MSC: занято, больше накопителей не поддерживаем\n"); return; }
    Msc& m = g_msc[idx];

    u8* keepData = m.data; u64 keepDataPhys = m.dataPhys;
    u8* keepCbw = m.cbw; u64 keepCbwPhys = m.cbwPhys;
    u8* keepCsw = m.csw; u64 keepCswPhys = m.cswPhys;
    m = Msc{};
    m.data = keepData; m.dataPhys = keepDataPhys; m.cbw = keepCbw; m.cbwPhys = keepCbwPhys; m.csw = keepCsw; m.cswPhys = keepCswPhys;
    g_mscDev[idx] = d;
    Dev& dev = g_mscDev[idx];
    int inDci = bulkIn * 2 + 1, outDci = bulkOut * 2 + 0;
    ringInit(m.inRing);
    ringInit(m.outRing);

    control(dev, 0x00, 0x09, 1, 0, 0, false);

    memset(dev.inctx, 0, 4096);
    u32* icc = reinterpret_cast<u32*>(dev.inctx);
    icc[1] = (1u << 0) | (1u << inDci) | (1u << outDci);
    u32* sctx = reinterpret_cast<u32*>(dev.inctx + g_ctxSize);
    int maxDci = inDci > outDci ? inDci : outDci;
    sctx[0] = ((u32)maxDci << 27) | (speed << 20) | (route & 0xFFFFF);
    sctx[1] = ((u32)rootPort << 16);
    if (parentSlot && (speed == 1 || speed == 2))
        sctx[2] = ((u32)parentSlot & 0xFF) | (((u32)parentPort & 0xFF) << 8);
    u32* ei = reinterpret_cast<u32*>(dev.inctx + g_ctxSize * (inDci + 1));
    ei[1] = (6u << 3) | (3u << 1) | ((u32)bulkInMps << 16);
    ei[4] = (u32)bulkInMps;
    *reinterpret_cast<u64*>(reinterpret_cast<u8*>(ei) + 8) = m.inRing.phys | 1;
    u32* eo = reinterpret_cast<u32*>(dev.inctx + g_ctxSize * (outDci + 1));
    eo[1] = (2u << 3) | (3u << 1) | ((u32)bulkOutMps << 16);
    eo[4] = (u32)bulkOutMps;
    *reinterpret_cast<u64*>(reinterpret_cast<u8*>(eo) + 8) = m.outRing.phys | 1;

    Trb ev;
    u64 cp = ringPush(g_cmd, virt2phys(dev.inctx), 0, (12u << 10) | ((u32)dev.slot << 24));
    ringDoorbell(0, 0);
    if (waitEvent(&ev, 500, 33) != 1 || ev.param != cp) { note("  MSC: Configure EP не прошла\n"); g_enumError = true; return; }

    if (!m.data) {
        // Цепочка TRB сама режет данные по границам 64 КБ, выравнивать буфер незачем.
        u64 ph = pmm::allocContiguousBelow(MSC_MAX_CHUNK * 512 / 4096, 0x100000000ull);
        if (!ph) { note("  MSC: нет памяти под буфер\n"); return; }
        m.dataPhys = ph; m.data = reinterpret_cast<u8*>(pmm::phys2virt(ph));
        m.cbw = reinterpret_cast<u8*>(dma()); m.cbwPhys = virt2phys(m.cbw);
        m.csw = reinterpret_cast<u8*>(dma()); m.cswPhys = virt2phys(m.csw);
    }
    m.hc = g_curHc; m.slot = dev.slot; m.rootPort = rootPort; m.route = route;
    m.chunk = speed >= 4 ? MSC_MAX_CHUNK : MSC_CHUNK_USB2;
    m.mps = (u32)(bulkInMps > 0 ? bulkInMps : 512);
    m.inDci = inDci; m.outDci = outDci;
    m.ifNum = ifNum; m.inEp = (u8)(0x80 | bulkIn); m.outEp = (u8)bulkOut;

    for (int i = 0; i < 3; ++i) { if (scsiInquiry(m)) break; scsiRequestSense(m); }
    bool ready = false, noMedia = false;
    for (int i = 0; i < 40 && !ready; ++i) {
        ready = scsiTestUnitReady(m);
        if (ready) break;
        int key = scsiRequestSense(m);
        // Носителя нет (ключ 2, код 3A): это пустой кардридер или телефон.
        if (key == 2 && m.data[12] == 0x3A && i >= 2) { noMedia = true; break; }
        msleep(100);
    }
    if (noMedia) { note("  MSC: носителя нет, пропускаю\n"); return; }
    if (!ready) dputs("  MSC: TEST UNIT READY так и не прошла, пробуем дальше\n");
    bool cap = false;
    for (int i = 0; i < 5 && !cap; ++i) {
        cap = scsiReadCapacity(m);
        if (!cap) { scsiRequestSense(m); msleep(50); }
    }
    if (!cap) { note("  MSC: READ CAPACITY не прошла, считаю что носителя нет\n"); return; }
    if (m.blockSize != 512) { note("  MSC: размер блока != 512, не поддержан\n"); return; }
    m.gen = g_mscGen++;
    m.present = true;
    {
        Line l; l.s("накопитель ").s(m.vendor).s(" ").s(m.product).s(", ").u(m.blocks / 2048).s(" МБ");
        sumSet(l.b);
    }
    dputs("  >>> USB-НАКОПИТЕЛЬ готов, блоков "); dnum(m.blocks);
    dputs(" по "); dnum(m.blockSize); dputs(" байт\n");
}
}

namespace {
inline void put32le(u8* p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }
inline u32 get32le(const u8* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24); }

void resetEp0(Dev& d) {
    Trb ev;
    u64 cp = ringPush(g_cmd, 0, 0, (14u << 10) | (1u << 16) | ((u32)d.slot << 24));
    ringDoorbell(0, 0);
    waitEvent(&ev, 200, 33, cp);
    u64 deq = d.epRing.phys + (u64)d.epRing.enq * sizeof(Trb);
    cp = ringPush(g_cmd, deq | d.epRing.cycle, 0, (16u << 10) | (1u << 16) | ((u32)d.slot << 24));
    ringDoorbell(0, 0);
    waitEvent(&ev, 200, 33, cp);
}

bool rndisCmd(UsbNet& u, Dev& d, const u8* msg, int len) {
    memcpy(d.ctrlbuf, msg, (usize)len);
    if (!control(d, 0x21, 0x00, 0, (u16)u.ctlIf, (u16)len, false)) { resetEp0(d); return false; }
    u32 rid = get32le(msg + 8);
    for (int t = 0; t < 100; ++t) {
        msleep(t < 5 ? 2 : 10);
        memset(d.ctrlbuf, 0, 64);
        if (!control(d, 0xA1, 0x01, 0, (u16)u.ctlIf, 1024, true)) { resetEp0(d); continue; }
        u32 type = get32le(d.ctrlbuf);
        if (!(type & 0x80000000u)) continue;
        if (type == 0x80000007u) continue;
        if (get32le(d.ctrlbuf + 8) != rid) continue;
        return true;
    }
    return false;
}

bool rndisInit(UsbNet& u, Dev& d) {
    u8 m[64];
    memset(m, 0, sizeof m);
    put32le(m, 2); put32le(m + 4, 24); put32le(m + 8, u.reqId++);
    put32le(m + 12, 1); put32le(m + 16, 0); put32le(m + 20, NET_RXBUF);
    if (!rndisCmd(u, d, m, 24) || get32le(d.ctrlbuf + 12) != 0) { klog::f("usbnet: RNDIS INITIALIZE не прошёл\n"); return false; }

    static const u32 OIDS[2] = { 0x01010101u, 0x01010102u };
    for (u32 oid : OIDS) {
        memset(m, 0, sizeof m);
        put32le(m, 4); put32le(m + 4, 28); put32le(m + 8, u.reqId++); put32le(m + 12, oid);
        if (rndisCmd(u, d, m, 28) && get32le(d.ctrlbuf + 12) == 0) {
            u32 ilen = get32le(d.ctrlbuf + 16), ioff = get32le(d.ctrlbuf + 20);
            if (ilen >= 6 && ioff + 8 + 6 <= 1024) { memcpy(u.nif.mac, d.ctrlbuf + 8 + ioff, 6); break; }
        }
    }

    memset(m, 0, sizeof m);
    put32le(m, 5); put32le(m + 4, 32); put32le(m + 8, u.reqId++); put32le(m + 12, 0x0001010Eu);
    put32le(m + 16, 4); put32le(m + 20, 20); put32le(m + 28, 0x01 | 0x02 | 0x08);
    if (!rndisCmd(u, d, m, 32) || get32le(d.ctrlbuf + 12) != 0) { klog::f("usbnet: RNDIS не принял фильтр пакетов\n"); return false; }

    // Телефон отдаёт сеть не сразу: пока раздача не поднялась, он отвечает
    // "связи нет". Ждём до трёх секунд, но дальше идём в любом случае.
    for (int t = 0; t < 30; ++t) {
        memset(m, 0, sizeof m);
        put32le(m, 4); put32le(m + 4, 28); put32le(m + 8, u.reqId++); put32le(m + 12, 0x00010114u);
        if (!rndisCmd(u, d, m, 28) || get32le(d.ctrlbuf + 12) != 0) break;
        u32 ioff = get32le(d.ctrlbuf + 20);
        if (ioff + 8 + 4 > 1024) break;
        u32 st = get32le(d.ctrlbuf + 8 + ioff);
        if (st == 0) { klog::f("usbnet: RNDIS связь есть\n"); return true; }
        msleep(100);
    }
    klog::f("usbnet: RNDIS связи пока нет, пробую работать\n");
    return true;
}

// CDC NCM: пакеты ходят пачками (NTB) с заголовком NTH16 и таблицей NDP16. Пока
// данные выключены (альтернатива 0), просим 16-битный формат и пачки не больше
// нашего приёмного буфера.
constexpr u32 NCM_TX_HDR = cdcncm::TX_HDR;
void ncmPrepare(Dev& d, const NetDesc& nd) {
    if (control(d, 0xA1, 0x80, 0, (u16)nd.ctlIf, 28, true)) {      // GET_NTB_PARAMETERS
        u32 inMax = get32le(d.ctrlbuf + 4);
        dputs("  NCM: пачка на приём до "); dnum(inMax); dputs(" байт\n");
    } else ctrlFail("NCM GET_NTB_PARAMETERS");
    control(d, 0x21, 0x84, 0, (u16)nd.ctlIf, 0, false);           // SET_NTB_FORMAT: 16 бит
    put32le(d.ctrlbuf, NET_RXBUF);
    if (!control(d, 0x21, 0x86, 0, (u16)nd.ctlIf, 4, false))       // SET_NTB_INPUT_SIZE
        ctrlFail("NCM SET_NTB_INPUT_SIZE");
}

void rxPush(UsbNet& u, const u8* d, u32 n);

bool ecmInit(UsbNet& u, Dev& d, const NetDesc& nd) {

    if (nd.macStr && control(d, 0x80, 0x06, (u16)(0x0300 | nd.macStr), 0x0409, 255, true)) {
        const u8* p = d.ctrlbuf + 2;
        auto hx = [](u8 c) -> int { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : 0; };
        for (int i = 0; i < 6; ++i) u.nif.mac[i] = (u8)((hx(p[i * 4]) << 4) | hx(p[i * 4 + 2]));
    }
    control(d, 0x21, 0x43, 0x0C, (u16)u.ctlIf, 0, false);
    return true;
}

bool netSend(net::Netif* nif, const u8* f, int len) {
    UsbNet& u = *static_cast<UsbNet*>(nif->drv);
    if (len > 1600 || !u.present) return false;
    Guard g(u.qlock);
    if (u.txCount >= NETQ) return false;
    NetFrame& fr = u.txq[(u.txHead + u.txCount) % NETQ];
    memcpy(fr.data, f, (usize)len);
    fr.len = (u16)len;
    ++u.txCount;
    return true;
}

int netPoll(net::Netif* nif, u8* buf, int cap) {
    UsbNet& u = *static_cast<UsbNet*>(nif->drv);
    Guard g(u.qlock);
    if (!u.rxCount) return 0;
    NetFrame& fr = u.rxq[u.rxHead];
    int n = fr.len <= cap ? fr.len : 0;
    if (n) memcpy(buf, fr.data, (usize)n);
    u.rxHead = (u.rxHead + 1) % NETQ;
    --u.rxCount;
    return n;
}

void netTick(net::Netif* nif) { nif->link = static_cast<UsbNet*>(nif->drv)->present; }

void rxPush(UsbNet& u, const u8* d, u32 n) {
    if (n < 14 || n > 1600) return;
    Guard g(u.qlock);
    if (u.rxCount >= NETQ) { u.nif.rxDrops++; return; }
    NetFrame& fr = u.rxq[(u.rxHead + u.rxCount) % NETQ];
    memcpy(fr.data, d, n);
    fr.len = (u16)n;
    ++u.rxCount;
}

void postRx(UsbNet& u) {
    bool any = false;
    for (int k = 0; k < NET_RXN; ++k) {
        if (u.rxPosted[k]) continue;
        u.rxTrb[k] = ringPush(u.inRing, u.rxPhys + (u64)k * NET_RXBUF, NET_RXBUF, (1u << 10) | (1u << 5) | (1u << 2));
        u.rxPosted[k] = true;
        any = true;
    }
    if (any) ringDoorbell((u32)u.slot, (u32)u.inDci);
}

void netClearHalt(UsbNet& u, Ring& ring, int dci, u8 epAddr) {
    Trb ev;
    u64 cp = ringPush(g_cmd, 0, 0, (14u << 10) | ((u32)dci << 16) | ((u32)u.slot << 24));
    ringDoorbell(0, 0);
    waitEvent(&ev, 200, 33, cp);
    u64 deq = ring.phys + (u64)ring.enq * sizeof(Trb);
    cp = ringPush(g_cmd, deq | ring.cycle, 0, (16u << 10) | ((u32)dci << 16) | ((u32)u.slot << 24));
    ringDoorbell(0, 0);
    waitEvent(&ev, 200, 33, cp);
    if (epAddr) control(u.kind == 3 ? g_wifiDev : g_netDev, 0x02, 0x01, 0, epAddr, 0, false);
}

void netRxDone(UsbNet& u, const Trb& ev, int cc) {
    int k = 0;
    while (k < NET_RXN && !(u.rxPosted[k] && u.rxTrb[k] == ev.param)) ++k;
    if (k == NET_RXN) return;
    u.rxPosted[k] = false;
    const u8* buf = u.rxBuf + (u64)k * NET_RXBUF;
    if (cc == 1 || cc == 13) {
        u32 got = NET_RXBUF - (ev.status & 0xFFFFFF);
        if (got > NET_RXBUF) got = 0;
        if (u.kind == 3) g_wifiDrv->receive(buf, (int)got);
        else if (u.kind == 2) rxPush(u, buf, got);
        else if (u.kind == 4) cdcncm::unwrap(buf, got, [&](const u8* f, u32 n) { rxPush(u, f, n); });
        else {
            u32 off = 0;
            while (off + 44 <= got) {
                const u8* m = buf + off;
                u32 type = get32le(m), mlen = get32le(m + 4);
                if (type != 1 || mlen < 44 || off + mlen > got) break;
                u32 doff = get32le(m + 8), dlen = get32le(m + 12);
                if (8 + doff + dlen <= mlen) rxPush(u, m + 8 + doff, dlen);
                off += mlen;
            }
        }
    } else if (cc == 6) {
        for (int j = 0; j < NET_RXN; ++j) u.rxPosted[j] = false;
        netClearHalt(u, u.inRing, u.inDci, (u8)(0x80 | (u.inDci - 1) / 2));
    }
    postRx(u);
}

bool wifiControl(void*, u8 type, u8 req, u16 value, u16 index, void* data, u16 length) {
    if (length > 4096) return false;
    Dev& d = g_wifiDev;
    if (!(type & 0x80) && length) memcpy(d.ctrlbuf, data, length);
    bool result = control(d, type, req, value, index, length, (type & 0x80) != 0);
    if (result && (type & 0x80) && length) memcpy(data, d.ctrlbuf, length);
    if (!result) resetEp0(d);
    return result;
}
bool wifiSend(void*, const u8* data, int length) {
    auto& u = g_uwifi;
    if (!u.present || length < 0 || length > 4096) return false;
    memcpy(u.txBuf, data, length);
    int cc = bulkXferRaw(u.hc, u.slot, u.outRing, u.outDci, u.txPhys, (u32)length);
    if (cc == 6) netClearHalt(u, u.outRing, u.outDci, (u8)(u.outDci/2));
    return cc == 1;
}
void serviceWifi() {
    auto& u = g_uwifi;
    if (!u.present) return;
    loadHc(u.hc); g_wifiDrv->service(); saveHc(u.hc);
}
void serviceNet() {
    UsbNet& u = g_unet;
    if (!u.present) return;
    loadHc(u.hc);
    for (int k = 0; k < NETQ; ++k) {
        u16 len;
        {
            Guard g(u.qlock);
            if (!u.txCount) break;
            NetFrame& fr = u.txq[u.txHead];
            len = fr.len;
            if (u.kind == 1) {
                memset(u.txBuf, 0, 44);
                put32le(u.txBuf, 1); put32le(u.txBuf + 4, 44u + len);
                put32le(u.txBuf + 8, 36); put32le(u.txBuf + 12, len);
                memcpy(u.txBuf + 44, fr.data, len);
            } else if (u.kind == 4) {
                cdcncm::wrap(u.txBuf, fr.data, len, (u16)u.reqId++);
            } else memcpy(u.txBuf, fr.data, len);
            u.txHead = (u.txHead + 1) % NETQ;
            --u.txCount;
        }
        u32 total = u.kind == 1 ? 44u + len : u.kind == 4 ? NCM_TX_HDR + len : len;
        int cc = bulkXferRaw(u.hc, u.slot, u.outRing, u.outDci, u.txPhys, total);

        if (cc == 1 && u.outMps && total % u.outMps == 0) bulkXferRaw(u.hc, u.slot, u.outRing, u.outDci, u.txPhys, 0);
        if (cc == 1 || cc == 13) { } else if (cc == 6) netClearHalt(u, u.outRing, u.outDci, (u8)(u.outDci / 2));
    }
    postRx(u);
    saveHc(u.hc);
}
}

namespace {
void setupNet(Dev& d, int rootPort, u32 route, int parentSlot, int parentPort, u32 speed, const NetDesc& nd) {
    UsbNet& u = nd.kind == 3 ? g_uwifi : g_unet;
    if (u.present) { releaseDev(d); return; }
    Dev& dev = nd.kind == 3 ? g_wifiDev : g_netDev;
    dev = d;
    control(dev, 0x00, 0x09, (u16)(nd.cfgValue ? nd.cfgValue : 1), 0, 0, false);

    int inDci = nd.in * 2 + 1, outDci = nd.out * 2;
    ringInit(u.inRing); ringInit(u.outRing);
    memset(dev.inctx, 0, 4096);
    u32* icc = reinterpret_cast<u32*>(dev.inctx);
    icc[1] = (1u << 0) | (1u << inDci) | (1u << outDci);
    u32* sctx = reinterpret_cast<u32*>(dev.inctx + g_ctxSize);
    int maxDci = inDci > outDci ? inDci : outDci;
    sctx[0] = ((u32)maxDci << 27) | (speed << 20) | (route & 0xFFFFF);
    sctx[1] = ((u32)rootPort << 16);
    if (parentSlot && (speed == 1 || speed == 2))
        sctx[2] = ((u32)parentSlot & 0xFF) | (((u32)parentPort & 0xFF) << 8);
    u32* ei = reinterpret_cast<u32*>(dev.inctx + g_ctxSize * (inDci + 1));
    ei[1] = (6u << 3) | (3u << 1) | ((u32)nd.inMps << 16);
    ei[4] = (u32)nd.inMps;
    *reinterpret_cast<u64*>(reinterpret_cast<u8*>(ei) + 8) = u.inRing.phys | 1;
    u32* eo = reinterpret_cast<u32*>(dev.inctx + g_ctxSize * (outDci + 1));
    eo[1] = (2u << 3) | (3u << 1) | ((u32)nd.outMps << 16);
    eo[4] = (u32)nd.outMps;
    *reinterpret_cast<u64*>(reinterpret_cast<u8*>(eo) + 8) = u.outRing.phys | 1;
    Trb ev;
    u64 cp = ringPush(g_cmd, virt2phys(dev.inctx), 0, (12u << 10) | ((u32)dev.slot << 24));
    ringDoorbell(0, 0);
    if (waitEvent(&ev, 500, 33) != 1 || ev.param != cp) { dputs("  USB-модем: Configure EP не прошла\n"); g_enumError = true; return; }

    if (!u.rxBuf) {
        u.rxPhys = pmm::allocContiguousBelow(NET_RXBUF * NET_RXN / 4096, 0x100000000ull);
        u.txPhys = pmm::allocContiguousBelow(1, 0x100000000ull);
        if (!u.rxPhys || !u.txPhys) { dputs("  USB-модем: нет памяти\n"); return; }
        u.rxBuf = static_cast<u8*>(pmm::phys2virt(u.rxPhys));
        u.txBuf = static_cast<u8*>(pmm::phys2virt(u.txPhys));
    }
    u.kind = nd.kind; u.hc = g_curHc; u.slot = dev.slot; u.rootPort = rootPort; u.route = route;
    u.inDci = inDci; u.outDci = outDci; u.inMps = (u16)nd.inMps; u.outMps = (u16)nd.outMps;
    u.ctlIf = nd.ctlIf; u.dataIf = nd.dataIf;
    for (int j = 0; j < NET_RXN; ++j) u.rxPosted[j] = false;
    u.rxCount = u.txCount = 0; u.rxHead = u.txHead = 0;
    u.nif = net::Netif{};
    if (nd.kind == 4) ncmPrepare(dev, nd);
    if (nd.dataAlt) control(dev, 0x01, 0x0B, (u16)nd.dataAlt, (u16)nd.dataIf, 0, false);
    klog::f("usbnet: иф %d, данные иф %d альт %d, эп in %d/%d, out %d/%d\n",
            nd.ctlIf, nd.dataIf, nd.dataAlt, nd.in, nd.inMps, nd.out, nd.outMps);
    if (nd.kind == 3) {
        u.present = true;
        g_wifiDrv = nd.wifi;
        bool ready = g_wifiDrv->attach({nullptr, wifiControl, wifiSend});
        if (!ready) {
            u.present = false; releaseDev(dev);
            klog::f("usb: Wi-Fi %s: %s\n", g_wifiDrv->name, g_wifiDrv->status()); return;
        }
        postRx(u); return;
    }
    bool ok = nd.kind == 1 ? rndisInit(u, dev) : ecmInit(u, dev, nd);
    if (!ok) { dputs("  USB-модем: не инициализировался\n"); g_enumError = true; return; }
    bool zero = true; for (int i = 0; i < 6; ++i) if (u.nif.mac[i]) zero = false;
    if (zero) { u.nif.mac[0] = 0x02; u.nif.mac[1] = 0x59; u.nif.mac[5] = (u8)dev.slot; }

    const char* d1 = nd.kind == 1 ? "USB-модем (RNDIS)" : nd.kind == 4 ? "USB-сеть (CDC-NCM)" : "USB-модем (CDC-ECM)";
    int k = 0; for (; d1[k]; ++k) u.nif.desc[k] = d1[k]; u.nif.desc[k] = 0;
    u.nif.kind = 1;
    u.nif.drv = &u;
    u.nif.send = netSend;
    u.nif.poll = netPoll;
    u.nif.tick = netTick;
    u.present = true;
    u.nif.link = true;
    postRx(u);
    dputs("  >>> USB-МОДЕМ готов\n");
    klog::f("usbnet: %s на порту %d\n", d1, rootPort);
    net::addIf(&u.nif);
}
}

namespace {
// Панель Мостех без сенсора бесполезна, поэтому сдаваться на нём нельзя.
constexpr u64 TOUCH_RETRY_S = 10;
constexpr int TOUCH_EP_TRIES = 5;

bool touchPresent() {
    for (int i = 0; i < g_ndev; ++i) if (g_dev[i].used && g_dev[i].type == 3) return true;
    return false;
}

// Сенсора нет: порты, от которых отступились после нескольких отказов, пробуем заново.
void retryLostTouch() {
    if (!board::mostech() || touchPresent()) return;
    static u64 last = 0;
    static int said = 0;
    u64 hz = pit::hz() ? pit::hz() : 100, now = pit::ticks();
    if (now - last < TOUCH_RETRY_S * hz) return;
    last = now;
    if (said < 5) { ++said; klog::f("usb: сенсора панели не видно, пробую порты заново\n"); }
    for (auto& h : g_hub) if (h.used)
        for (int p = 1; p <= h.nports && p < 16; ++p) { h.tries[p] = 0; h.fails[p] = 0; }
}

// Точка сенсора не поднялась и после сбросов: заводим устройство с нуля, будто его
// выдернули и воткнули. Раньше сенсор в таком случае молчал до перезагрузки.
void reviveTouch(Dev& d) {
    klog::f("usb: сенсор %04x:%04x не отвечает, подключаю заново\n", d.vid, d.pid);
    int rootPort = d.rootPort;
    u32 route = d.route;
    for (auto& h : g_hub) {
        if (!h.used || h.hc != g_curHc || h.rootPort != rootPort || !route) continue;
        int shift = 4 * (h.tier - 1);
        int p = (int)((route >> shift) & 0xF);
        if (!p || (h.route | ((u32)p << shift)) != route) continue;
        dropBehindHub(h, p);
        h.live &= (u16)~(1u << p);
        h.tries[p] = 0; h.fails[p] = 0;
        return;
    }
    dropDevicesOnPort(rootPort);
    g_portDone[rootPort] = false;
    g_portTries[rootPort] = 1;       // порт включён, поэтому нужен сброс
}
}

[[noreturn]] void thread() {
    if (!g_inited) { init(); g_inited = true; }
    g_ownerTid = sched::current();
    u64 lastScan = pit::ticks(), lastHubScan = lastScan;
    // Запрос к флешке ждёт, пока его возьмут: проверяем очередь после каждого медленного шага,
    // а не раз за проход. Иначе зависший хаб или Wi-Fi задерживали каждый сектор.
    auto serveDisk = []() {
        if (g_reqState != 1) return;
        bool ok = usbTransfer(g_reqDev, g_reqLba, g_reqBuf, g_reqCount, g_reqWrite != 0);
        g_reqState = ok ? 2 : 3;
        sched::wake(g_reqTid);    // ждущий спит по тику: будим сразу
    };
    for (;;) {
        // Здесь стоял continue: снимок шлёт запросы вплотную, и до опроса мыши
        // очередь не доходила, пока не допишется весь файл.
        serveDisk();

        {
            u64 hz = pit::hz() ? pit::hz() : 100;
            u64 period = g_ndev ? hz / 3 : hz;
            if (pit::ticks() - lastScan > period) {
                lastScan = pit::ticks();
                // Хабы раз в секунду: каждый порт - запрос статуса, чаще незачем.
                bool hubs = pit::ticks() - lastHubScan >= hz;
                if (hubs) { lastHubScan = pit::ticks(); retryLostTouch(); }
                for (int c = 0; c < g_nhc; ++c) { loadHc(c); scanRoots(); if (hubs) rescanHubs(); saveHc(c); serveDisk(); }
            }
        }
        serviceNet();
        serveDisk();
        serviceWifi();
        serveDisk();
        serviceCam();
        serviceBt();
        if (g_ndev == 0 && !g_unet.present && !g_uwifi.present && !uaPresent() && !micPresent() && !camAny() && !btPresent()) {
            bool anyMsc = false; for (auto& m : g_msc) anyMsc |= m.present;
            if (anyMsc) { for (int k = 0; k < 50 && g_reqState != 1; ++k) msleep(1); }
            else msleep(100);
            continue;
        }

        {
            u8 want = keyboard::leds();
            for (int i = 0; i < g_ndev; ++i) {
                Dev& d = g_dev[i];
                if (!d.used || d.type != 1 || !d.input || d.ledsSent == want || d.secondary) continue;
                loadHc(d.hc);
                // В режиме отчётов с номерами огоньки живут в отчёте с номером клавиш.
                u8 id = 0;
                if (d.byMap && d.in.ids) for (int k = 0; k < d.in.n && !id; ++k) if (d.in.f[k].page == hidinput::PAGE_KEYS) id = d.in.f[k].id;
                d.ctrlbuf[2048] = id ? id : want;
                d.ctrlbuf[2049] = want;
                control(d, 0x21, 0x09, (u16)(0x0200 | id), (u16)d.ifNum, id ? 2 : 1, false, d.ctrlPhys + 2048);
                d.ledsSent = want;
                saveHc(d.hc);
            }
        }

        bool any = false;
        for (int c = 0; c < g_nhc; ++c) {
            loadHc(c);

            for (int i = 0; i < g_ndev; ++i) {
                Dev& d = g_dev[i];
                if (d.hc != c) continue;
                u32* ep = reinterpret_cast<u32*>(d.devctx + g_ctxSize * d.epDci);
                // После STALL/ошибки передачи endpoint может остаться не только
                // HALTED (2), но и ERROR (4). В обоих случаях следующий отчёт
                // сам уже не придёт, поэтому сбрасываем endpoint и отпускаем
                // состояния ввода, которые могли не получить release-отчёт.
                u32 epState = ep[0] & 0x7;
                bool stuck = epState == 2 || epState == 4;
                if (stuck && d.type == 3 && !d.secondary && d.resetTries >= TOUCH_EP_TRIES) {
                    reviveTouch(d);
                    break;               // таблица устройств сдвинулась
                }
                if (stuck && d.resetTries < 5) {
                    d.resetTries++;
                    releaseKeys(d);
                    if (d.type == 2) mouse::resetUsbState();
                    resetEp(d);
                }
            }

            Trb ev;
            for (int guard = 0; guard < 64; ++guard) {
                int cc = pollEvent(&ev);
                if (cc < 0) break;
                handleXfer(c, ev, cc);
                any = true;
            }
            saveHc(c);
        }
        if (!any && g_reqState != 1) msleep(1);
    }
}

// Меню режимов работает до планировщика, потока USB ещё нет: события клавиатуры,
// мыши и сенсора разбираем сами. Когда поток есть, он хозяин колец, и тут ничего.
void pumpInput() {
    if (!g_inited || g_ownerTid >= 0) return;
    for (int c = 0; c < g_nhc; ++c) {
        loadHc(c);
        Trb ev;
        for (int guard = 0; guard < 64; ++guard) {
            int cc = pollEvent(&ev);
            if (cc < 0) break;
            handleXfer(c, ev, cc);
        }
        saveHc(c);
    }
}

bool rescanFor(u64 ms) {
    if (!g_inited || g_ownerTid >= 0) return false;
    auto count = [] { int n = 0; for (auto& m : g_msc) n += m.present; return n; };
    int before = count();
    u64 hz = pit::hz() ? pit::hz() : 100, t0 = pit::ticks();
    for (;;) {
        for (int c = 0; c < g_nhc; ++c) { loadHc(c); scanRoots(); saveHc(c); }
        if (count() > before) return true;
        if ((pit::ticks() - t0) * 1000 / hz >= ms) return false;
        msleep(100);
    }
}

int legacyControllers() { return g_legacyHc; }

bool pending() {
    for (int c = 0; c < g_nhc; ++c) {
        loadHc(c);
        for (int p = 1; p <= g_maxPorts; ++p) {
            u32 sc = rd(g_op, 0x400 + (u64)(p - 1) * 0x10);
            if ((sc & 1) && !g_portDone[p] && g_portTries[p] < 5) return true;
        }
    }
    return false;
}

void initSync() { if (!g_inited) { init(); g_inited = true; } }

DiskStats diskStats() { return g_disk; }
int controllerCount() { return g_nhc; }
// Читается из чужого потока без замка: для снимка на экран этого хватает.
bool controllerState(int i, HcState& out) {
    if (i < 0 || i >= g_nhc) return false;
    const Hc& h = g_hc[i];
    bool live = i == g_curHc;
    volatile u8* op = live ? g_op : h.op;
    volatile u8* rt = live ? g_rt : h.rt;
    const Trb* evt = live ? g_evt : h.evt;
    int deq = live ? g_evtDeq : h.evtDeq;
    u8 ccs = live ? g_evtCcs : h.evtCcs;
    if (!op || !rt || !evt) return false;
    out.usbsts = rd(op, 0x04);
    u64 erdp = (u64)rd(rt, 0x38) | ((u64)rd(rt, 0x3C) << 32);
    u64 base = live ? g_evtPhys : h.evtPhys;
    out.hwDeq = (int)(((erdp & ~0xFull) - base) / sizeof(Trb));
    out.deq = deq;
    out.pending = (evt[deq].control & 1) == ccs;
    return true;
}
bool usbDiskPresent() { for (auto& m : g_msc) if (m.present) return true; return false; }
int  usbFirstDisk() { for (int i = 0; i < MAX_MSC; ++i) if (g_msc[i].present) return i; return -1; }
int  usbMaxDisks() { return MAX_MSC; }
bool usbDiskAt(int i) { return i >= 0 && i < MAX_MSC && g_msc[i].present; }
u64  usbDiskBlocks(int i) { return usbDiskAt(i) ? g_msc[i].blocks : 0; }
u32  usbDiskGen(int i) { return usbDiskAt(i) ? g_msc[i].gen : 0; }
const char* usbDiskVendor(int i) { return (i >= 0 && i < MAX_MSC) ? g_msc[i].vendor : ""; }
const char* usbDiskProduct(int i) { return (i >= 0 && i < MAX_MSC) ? g_msc[i].product : ""; }
bool usbDiskRead (int i, u32 lba, void* buf, u32 count)       { return usbRW(i, lba, reinterpret_cast<u8*>(buf), count, false); }
bool usbDiskWrite(int i, u32 lba, const void* buf, u32 count) { return usbRW(i, lba, reinterpret_cast<u8*>(const_cast<void*>(buf)), count, true); }

bool pollHotplug(int& type, bool& attached) {
    if (g_hotTail == g_hotHead) return false;
    type = g_hot[g_hotTail].type;
    attached = g_hot[g_hotTail].attached;
    g_hotTail = (g_hotTail + 1) & 7;
    return true;
}

bool usbRead (u32 lba, void* buf, u32 count)       { return usbRW(usbFirstDisk(), lba, reinterpret_cast<u8*>(buf), count, false); }
bool usbWrite(u32 lba, const void* buf, u32 count) { return usbRW(usbFirstDisk(), lba, reinterpret_cast<u8*>(const_cast<void*>(buf)), count, true); }
u64  usbBlocks() { int i = usbFirstDisk(); return i >= 0 ? g_msc[i].blocks : 0; }
}

// ---------- USB-звук (UAC1): гарнитуры и USB-карты ----------
// Изохронная точка вывода: каждый пакет - одна TRB, пакет раз в 1 мс (или чаще на
// High Speed). Впереди держим около 24 мс, кольцо доливается по событиям завершения.
// Звук идёт сюда только когда он выбран выводом (audio::output), иначе тишина.
namespace yvak::xhci {
namespace {
constexpr int UA_SLOT = 1024;   // байт на пакет в буфере, по слоту на TRB кольца
// 24 мс не хватало на Мостехе: сброс порта хаба спит 50+ мс, и кольцо пустело (underrun 18
// за полминуты, на слух щелчки). 48 мс задержки на слух незаметно, а в кольце 63 места.
constexpr int UA_AHEAD = 48;    // пакетов в очереди
constexpr int UA_SRC = 64;      // кадров 48 кГц из микшера за раз

struct UsbAudio {
    bool present = false;
    int hc = 0, slot = 0, rootPort = 0, dci = 0;
    Ring ring;
    u8* buf = nullptr; u64 bufPhys = 0;
    int inflight = 0;
    u32 rate = 48000; int ch = 2, bytes = 2, mps = 192;
    u32 pps = 1000, acc = 0;
    u32 step = 65536, frac = 65536;     // пересчёт частоты 48 кГц -> rate, 16.16
    i16 prev[2] = {}, cur[2] = {};
    i16 src[UA_SRC * 2] = {};
    int srcN = 0, srcI = 0;
    char name[64] = {};
    u32 packets = 0, underruns = 0, errors = 0;
};
UsbAudio g_ua;
Dev g_uaDev;

// После STALL на нулевой точке контроллер её останавливает: сбрасываем и ставим
// указатель кольца туда, куда пишем дальше, иначе все следующие запросы молчат.
void ep0Recover(Dev& d) {
    Trb ev;
    ringPush(g_cmd, 0, 0, (14u << 10) | (1u << 16) | ((u32)d.slot << 24));
    ringDoorbell(0, 0);
    waitEvent(&ev, 200, 33);
    u64 deq = d.epRing.phys + (u64)d.epRing.enq * sizeof(Trb);
    ringPush(g_cmd, deq | d.epRing.cycle, 0, (16u << 10) | (1u << 16) | ((u32)d.slot << 24));
    ringDoorbell(0, 0);
    waitEvent(&ev, 200, 33);
}
bool controlTry(Dev& d, u8 rt_, u8 req, u16 val, u16 idx, u16 len, bool in) {
    if (control(d, rt_, req, val, idx, len, in)) return true;
    ep0Recover(d);
    return false;
}

void uaNextSrc(i16* lr) {
    if (g_ua.srcI >= g_ua.srcN) {
        audio::mixFor(audio::OUT_USB, g_ua.src, UA_SRC);
        g_ua.srcN = UA_SRC; g_ua.srcI = 0;
    }
    lr[0] = g_ua.src[g_ua.srcI * 2]; lr[1] = g_ua.src[g_ua.srcI * 2 + 1];
    ++g_ua.srcI;
}

// Один пакет: столько кадров, сколько приходится на этот интервал при частоте rate.
int uaPacket(u8* out) {
    UsbAudio& u = g_ua;
    u.acc += u.rate;
    u32 n = u.acc / u.pps; u.acc %= u.pps;
    int fb = u.ch * u.bytes;
    if ((int)n * fb > u.mps) n = (u32)(u.mps / fb);
    u8* p = out;
    for (u32 k = 0; k < n; ++k) {
        while (u.frac >= 65536) {
            u.prev[0] = u.cur[0]; u.prev[1] = u.cur[1];
            uaNextSrc(u.cur);
            u.frac -= 65536;
        }
        i32 l = u.prev[0] + (i32)(((i64)(u.cur[0] - u.prev[0]) * u.frac) >> 16);
        i32 r = u.prev[1] + (i32)(((i64)(u.cur[1] - u.prev[1]) * u.frac) >> 16);
        u.frac += u.step;
        i32 s[2] = { u.ch == 1 ? (l + r) / 2 : l, r };
        for (int c = 0; c < u.ch; ++c) {
            if (u.bytes == 3) *p++ = 0;
            *p++ = (u8)(s[c] & 0xFF); *p++ = (u8)((s[c] >> 8) & 0xFF);
        }
    }
    return (int)(p - out);
}

void uaFill() {
    UsbAudio& u = g_ua;
    if (!u.present) return;
    bool any = false;
    while (u.inflight < UA_AHEAD) {
        int idx = u.ring.enq;
        u8* slotBuf = u.buf + idx * UA_SLOT;
        int len = uaPacket(slotBuf);
        // SIA: ставить в ближайший свободный интервал, номер кадра не считаем.
        ringPush(u.ring, u.bufPhys + (u64)idx * UA_SLOT, (u32)len, (5u << 10) | (1u << 5) | (1u << 31));
        ++u.inflight; ++u.packets; any = true;
    }
    if (any) ringDoorbell(u.slot, u.dci);
}

// Событие завершения от точки звука. true - событие наше.
bool uaEvent(int c, const Trb& ev, int cc) {
    UsbAudio& u = g_ua;
    if (!u.present || c != u.hc) return false;
    int slot = (ev.control >> 24) & 0xFF, ep = (ev.control >> 16) & 0x1F;
    if (slot != u.slot || ep != u.dci) return false;
    if (cc != 1 && cc != 13 && cc != 14 && u.errors < 4)
        klog::f("usb: звук, пакет cc=%d, в очереди %d, всего %u\n", cc, u.inflight, u.packets);
    // Ring Underrun/Overrun (14/15) не завершают ни одной нашей TRB: контроллер лишь
    // сообщает, что кольцо в какой-то миг было пусто. Счётчик очереди не трогаем,
    // иначе дольём поверх ещё не сыгранных пакетов и затрём кольцо.
    if (cc == 14 || cc == 15) { ++u.underruns; return true; }
    if (cc != 1 && cc != 13) ++u.errors;
    if (u.inflight > 0) --u.inflight;
    uaFill();
    return true;
}

void readName(Dev& d, int strIdx, char* out, int cap) {
    out[0] = 0;
    if (!strIdx || !control(d, 0x80, 0x06, (u16)(0x0300 | strIdx), 0x0409, 255, true)) return;
    int len = d.ctrlbuf[0], o = 0;
    for (int i = 2; i + 1 < len && o < cap - 4; i += 2) {
        u32 cp = d.ctrlbuf[i] | ((u32)d.ctrlbuf[i + 1] << 8);
        if (cp < 0x80) out[o++] = (char)cp;
        else if (cp < 0x800) { out[o++] = (char)(0xC0 | (cp >> 6)); out[o++] = (char)(0x80 | (cp & 0x3F)); }
        else { out[o++] = (char)(0xE0 | (cp >> 12)); out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[o++] = (char)(0x80 | (cp & 0x3F)); }
    }
    while (o > 0 && out[o - 1] == ' ') --o;
    out[o] = 0;
}

// Громкость в самой гарнитуре на максимум и без глушения: громкостью правит наш микшер.
void uaUnmute(Dev& d, int fu, int acIf, const u8* ctl) {
    if (!fu || acIf < 0) { klog::f("usb: звук, блока громкости нет (FU %d, AC %d)\n", fu, acIf); return; }
    u16 idx = (u16)((fu << 8) | acIf);
    static const u8 UNKNOWN[uac::Desc::FU_CH] = { 3, 3, 3 };    // описание пустое: пробуем всё
    if (!ctl[0] && !ctl[1] && !ctl[2]) ctl = UNKNOWN;
    for (int ch = 0; ch < uac::Desc::FU_CH; ++ch) {
        if (!(ctl[ch] & 3)) continue;
        d.ctrlbuf[0] = 0;
        bool canMute = ctl[ch] & 1, canVol = ctl[ch] & 2;
        bool mute = canMute && controlTry(d, 0x21, 0x01, (u16)((1u << 8) | ch), idx, 1, false);
        bool max = canVol && controlTry(d, 0xA1, 0x83, (u16)((2u << 8) | ch), idx, 2, true);
        i16 vmax = max ? (i16)(d.ctrlbuf[0] | (d.ctrlbuf[1] << 8)) : 0;
        bool vol = max && controlTry(d, 0x21, 0x01, (u16)((2u << 8) | ch), idx, 2, false);
        // Что ответил блок громкости: на панели звук "есть, но не слышно" - первое, что смотреть.
        klog::f("usb: звук, FU %d канал %d: mute %s, громкость %s (max %d/256 дБ)\n", fu, ch,
                mute ? "снят" : canMute ? "нет ответа" : "общий", vol ? "на максимум" : max ? "не принята" : canVol ? "нет ответа" : "общая", (int)vmax);
    }
}

void setupAudio(Dev& d, int rootPort, u32 route, int parentSlot, int parentPort, u32 speed,
                const uac::Desc& ua, int cfgValue, int nameIdx) {
    UsbAudio& u = g_ua;
    if (u.present) { releaseDev(d); return; }
    u32 rate = 48000;
    int pi = uac::pick(ua.play, rate);
    if (pi < 0) { dputs("  USB-звук: нет подходящего формата\n"); releaseDev(d); return; }
    const uac::Format& f = ua.play.alt[pi];
    Dev& dev = g_uaDev;
    dev = d;
    readName(dev, nameIdx, u.name, sizeof(u.name));
    if (!u.name[0]) { const char* s = "USB-звук"; int k = 0; while (s[k]) { u.name[k] = s[k]; ++k; } u.name[k] = 0; }

    control(dev, 0x00, 0x09, (u16)(cfgValue ? cfgValue : 1), 0, 0, false);
    if (!controlTry(dev, 0x01, 0x0B, (u16)f.alt, (u16)ua.play.ifNo, 0, false)) {
        dputs("  USB-звук: SET_INTERFACE не прошёл\n"); releaseDev(dev); return;
    }
    if (f.freqCtl || f.nrates > 1 || f.continuous) {
        dev.ctrlbuf[0] = (u8)rate; dev.ctrlbuf[1] = (u8)(rate >> 8); dev.ctrlbuf[2] = (u8)(rate >> 16);
        controlTry(dev, 0x22, 0x01, 0x0100, (u16)f.ep, 3, false);
    }
    uaUnmute(dev, ua.playFu, ua.acIf, ua.playCtl);

    int dci = f.ep * 2;
    bool hs = speed >= 3;
    int ival = hs ? f.interval - 1 : f.interval - 1 + 3;
    if (ival < 0) ival = 0;
    if (ival > 15) ival = 15;
    u32 pps = hs ? (8000u >> (f.interval - 1 > 3 ? 3 : f.interval - 1)) : 1000u;

    ringInit(u.ring);
    if (!u.buf) {
        u.bufPhys = pmm::allocContiguousBelow(RING * UA_SLOT / 4096, 0x100000000ull);
        if (!u.bufPhys) { dputs("  USB-звук: нет памяти\n"); releaseDev(dev); return; }
        u.buf = static_cast<u8*>(pmm::phys2virt(u.bufPhys));
    }
    memset(dev.inctx, 0, 4096);
    u32* icc = reinterpret_cast<u32*>(dev.inctx);
    icc[1] = (1u << 0) | (1u << dci);
    u32* sctx = reinterpret_cast<u32*>(dev.inctx + g_ctxSize);
    sctx[0] = ((u32)dci << 27) | (speed << 20) | (route & 0xFFFFF);
    sctx[1] = ((u32)rootPort << 16);
    if (parentSlot && (speed == 1 || speed == 2))
        sctx[2] = ((u32)parentSlot & 0xFF) | (((u32)parentPort & 0xFF) << 8);
    u32* ec = reinterpret_cast<u32*>(dev.inctx + g_ctxSize * (dci + 1));
    u32 avg = rate / pps * (u32)(f.channels * f.bytes);
    ec[0] = ((u32)ival << 16);
    ec[1] = (1u << 3) | ((u32)f.mps << 16);
    ec[4] = avg | ((u32)f.mps << 16);
    *reinterpret_cast<u64*>(reinterpret_cast<u8*>(ec) + 8) = u.ring.phys | 1;
    Trb ev;
    u64 cp = ringPush(g_cmd, virt2phys(dev.inctx), 0, (12u << 10) | ((u32)dev.slot << 24));
    ringDoorbell(0, 0);
    if (waitEvent(&ev, 500, 33) != 1 || ev.param != cp) { dputs("  USB-звук: Configure EP не прошла\n"); releaseDev(dev); return; }

    u.hc = g_curHc; u.slot = dev.slot; u.rootPort = rootPort; u.dci = dci;
    u.rate = rate; u.ch = f.channels; u.bytes = f.bytes; u.mps = f.mps; u.pps = pps;
    u.acc = 0; u.step = (u32)((48000ull << 16) / rate); u.frac = 65536;
    u.srcN = u.srcI = 0; u.inflight = 0; u.packets = u.underruns = u.errors = 0;
    u.prev[0] = u.prev[1] = u.cur[0] = u.cur[1] = 0;
    u.present = true;
    klog::f("usb: звук \"%s\", %u Гц, каналов %d, %d бит, пакетов %u/с, порт %d\n",
            u.name, rate, f.channels, f.bytes * 8, pps, rootPort);
    dputs("  >>> USB-ЗВУК подключён\n");
    pushHot(HOT_AUDIO, true);
    uaFill();
}

void uaDrop(int port) {
    UsbAudio& u = g_ua;
    if (!u.present || u.hc != g_curHc || u.rootPort != port) return;
    u.present = false;
    u.inflight = 0;
    releaseDev(g_uaDev);
    freePage(u.ring.trb);
    u.ring = Ring{};
    klog::f("usb: звук отключён\n");
    pushHot(HOT_AUDIO, false);
}

// ---------- USB-микрофон (запись UAC1): fifine и подобные ----------
// Изохронная точка IN: по TRB на пакет (1 мс на Full Speed), впереди 32 пакета. Что
// пришло, уходит в audio::mic, там пересчёт в моно 48 кГц и кольцо для всех читателей.
constexpr int MIC_SLOT = 1024;
constexpr int MIC_AHEAD = 32;

struct UsbMic {
    bool present = false, shared = false;
    int hc = 0, slot = 0, rootPort = 0, dci = 0, mps = 0, inflight = 0;
    Ring ring{};
    u8* buf = nullptr;
    u64 bufPhys = 0;
    u32 packets = 0, errors = 0;
    char name[64] = {};
};
UsbMic g_mic;
Dev g_micDev;

void micFill() {
    UsbMic& m = g_mic;
    if (!m.present) return;
    bool any = false;
    while (m.inflight < MIC_AHEAD) {
        int idx = m.ring.enq;
        ringPush(m.ring, m.bufPhys + (u64)idx * MIC_SLOT, (u32)m.mps, (5u << 10) | (1u << 5) | (1u << 31));
        ++m.inflight; any = true;
    }
    if (any) ringDoorbell(m.slot, m.dci);
}

bool micEvent(int c, const Trb& ev, int cc) {
    UsbMic& m = g_mic;
    if (!m.present || c != m.hc) return false;
    int slot = (ev.control >> 24) & 0xFF, ep = (ev.control >> 16) & 0x1F;
    if (slot != m.slot || ep != m.dci) return false;
    if (cc == 14 || cc == 15) return true;               // кольцо было пусто: TRB не завершена
    if (m.inflight > 0) --m.inflight;
    if (cc == 1 || cc == 13) {
        u64 off = ev.param - m.ring.phys;
        int idx = (int)(off / sizeof(Trb));
        u32 residual = ev.status & 0xFFFFFF;
        u32 got = residual < (u32)m.mps ? (u32)m.mps - residual : 0;
        if (idx >= 0 && idx < RING && got) { audio::mic::usbPush(m.buf + (u64)idx * MIC_SLOT, got); ++m.packets; }
    } else if (m.errors++ < 4) {
        klog::f("usb: микрофон, пакет cc=%d\n", cc);
    }
    micFill();
    return true;
}

void setupMic(Dev& d, int rootPort, u32 route, int parentSlot, int parentPort, u32 speed,
              const uac::Desc& ua, int cfgValue, int nameIdx, bool shared) {
    UsbMic& m = g_mic;
    if (m.present) { if (!shared) releaseDev(d); return; }
    u32 rate = 48000;
    int ci = uac::pick(ua.cap, rate);
    if (ci < 0) { dputs("  микрофон: нет подходящего формата\n"); if (!shared) releaseDev(d); return; }
    const uac::Format& f = ua.cap.alt[ci];
    Dev& dev = shared ? d : g_micDev;
    if (!shared) {
        dev = d;
        control(dev, 0x00, 0x09, (u16)(cfgValue ? cfgValue : 1), 0, 0, false);
    }
    readName(dev, nameIdx, m.name, sizeof(m.name));
    if (!m.name[0]) scopy(m.name, (int)sizeof(m.name), "USB-микрофон");
    if (!controlTry(dev, 0x01, 0x0B, (u16)f.alt, (u16)ua.cap.ifNo, 0, false)) {
        dputs("  микрофон: SET_INTERFACE не прошёл\n"); if (!shared) releaseDev(dev); return;
    }
    if (f.freqCtl || f.nrates > 1 || f.continuous) {
        dev.ctrlbuf[0] = (u8)rate; dev.ctrlbuf[1] = (u8)(rate >> 8); dev.ctrlbuf[2] = (u8)(rate >> 16);
        controlTry(dev, 0x22, 0x01, 0x0100, (u16)(f.ep | 0x80), 3, false);
    }
    uaUnmute(dev, ua.capFu, ua.acIf, ua.capCtl);

    int dci = f.ep * 2 + 1;
    bool hs = speed >= 3;
    int ival = hs ? f.interval - 1 : f.interval - 1 + 3;
    if (ival < 0) ival = 0;
    if (ival > 15) ival = 15;
    u32 pps = hs ? (8000u >> (f.interval - 1 > 3 ? 3 : f.interval - 1)) : 1000u;

    ringInit(m.ring);
    if (!m.buf) {
        m.bufPhys = pmm::allocContiguousBelow(RING * MIC_SLOT / 4096, 0x100000000ull);
        if (!m.bufPhys) { dputs("  микрофон: нет памяти\n"); if (!shared) releaseDev(dev); return; }
        m.buf = static_cast<u8*>(pmm::phys2virt(m.bufPhys));
    }
    memset(dev.inctx, 0, 4096);
    u32* icc = reinterpret_cast<u32*>(dev.inctx);
    icc[1] = (1u << 0) | (1u << dci);
    // Слот: число контекстов - по самой старшей точке. У гарнитуры вывод уже заведён.
    int maxDci = dci;
    if (shared && g_ua.present && g_ua.slot == dev.slot && g_ua.dci > maxDci) maxDci = g_ua.dci;
    u32* sctx = reinterpret_cast<u32*>(dev.inctx + g_ctxSize);
    sctx[0] = ((u32)maxDci << 27) | (speed << 20) | (route & 0xFFFFF);
    sctx[1] = ((u32)rootPort << 16);
    if (parentSlot && (speed == 1 || speed == 2))
        sctx[2] = ((u32)parentSlot & 0xFF) | (((u32)parentPort & 0xFF) << 8);
    u32* ec = reinterpret_cast<u32*>(dev.inctx + g_ctxSize * (dci + 1));
    u32 avg = rate / pps * (u32)(f.channels * f.bytes);
    ec[0] = ((u32)ival << 16);
    ec[1] = (5u << 3) | ((u32)f.mps << 16);          // изохронная точка IN
    ec[4] = avg | ((u32)f.mps << 16);
    *reinterpret_cast<u64*>(reinterpret_cast<u8*>(ec) + 8) = m.ring.phys | 1;
    Trb ev;
    u64 cp = ringPush(g_cmd, virt2phys(dev.inctx), 0, (12u << 10) | ((u32)dev.slot << 24));
    ringDoorbell(0, 0);
    if (waitEvent(&ev, 500, 33) != 1 || ev.param != cp) {
        dputs("  микрофон: Configure EP не прошла\n");
        if (!shared) releaseDev(dev);
        return;
    }
    m.hc = g_curHc; m.slot = dev.slot; m.rootPort = rootPort; m.dci = dci; m.mps = f.mps;
    m.inflight = 0; m.packets = m.errors = 0; m.shared = shared;
    m.present = true;
    audio::mic::usbAttach(m.name, rate, f.channels, f.bytes);
    klog::f("usb: микрофон \"%s\", %u Гц, каналов %d, %d бит, порт %d%s\n",
            m.name, rate, f.channels, f.bytes * 8, rootPort, shared ? ", вместе с выводом" : "");
    micFill();
}

void micDrop(int port) {
    UsbMic& m = g_mic;
    if (!m.present || m.hc != g_curHc || m.rootPort != port) return;
    m.present = false;
    m.inflight = 0;
    if (!m.shared) releaseDev(g_micDev);
    freePage(m.ring.trb);
    m.ring = Ring{};
    audio::mic::usbDetach();
}

bool uaPresent() { return g_ua.present; }
bool micPresent() { return g_mic.present; }
Dev& uaDevRef() { return g_uaDev; }
bool uaOnPort(int hc, int port) { return g_ua.present && g_ua.hc == hc && g_ua.rootPort == port; }
}

bool audioPresent() { return g_ua.present; }
const char* audioName() { return g_ua.name; }
u32 audioRate() { return g_ua.present ? g_ua.rate : 0; }
int audioChannels() { return g_ua.present ? g_ua.ch : 0; }
u32 audioPackets() { return g_ua.packets; }
u32 audioUnderruns() { return g_ua.underruns; }
u32 audioErrors() { return g_ua.errors; }
}

#include "xhci_cam.inc"
#include "xhci_bt.inc"
