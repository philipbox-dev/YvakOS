// ЫвакОС - драйвер xHCI (USB) + HID boot-протокол (клавиатура/мышь).
// Первая версия: одно-сегментные кольца, опрос (без MSI).
//
// В QEMU (qemu-xhci) работает предсказуемо. На живом железе - как повезёт:
// у меня одна клавиатура заводится сразу, вторая молчит, пока её не передёрнешь
// в порт, и я до сих пор не понял почему - Enable Slot проходит, Address Device
// проходит, а Interrupt-эндпойнт не отдаёт ни одного отчёта. Отсюда и окно
// "USB-отладка" со счётчиками: без него тут вообще не за что зацепиться.
// Если ковыряешь этот файл - смотри туда, оно живое.
#include "xhci.hpp"
#include "pci.hpp"
#include "keyboard.hpp"
#include "mouse.hpp"
#include "../mem/pmm.hpp"
#include "../mem/vmm.hpp"
#include "../cpu/pit.hpp"
#include "../sched/sched.hpp"
#include "../lib/string.h"

namespace yvak::xhci {

using namespace yvak;

namespace {

struct [[gnu::packed]] Trb { u64 param; u32 status; u32 control; };

constexpr int RING = 64;          // TRB на кольцо

struct Ring { Trb* trb; u64 phys; int enq; u8 cycle; };

volatile u8* g_cap = nullptr;     // регистры capability
volatile u8* g_op  = nullptr;     // operational
volatile u8* g_rt  = nullptr;     // runtime
volatile u32* g_db = nullptr;     // doorbells
int g_ctxSize = 32;
int g_maxPorts = 0;
u64* g_dcbaa = nullptr;
bool g_portDone[256] = {};   // корневые порты, уже просканированные (для hot-plug)

Ring g_cmd;                       // командное кольцо
Trb* g_evt = nullptr;            // событийное кольцо
u64  g_evtPhys = 0;
int  g_evtDeq = 0;
u8   g_evtCcs = 1;

// --- Поддержка НЕСКОЛЬКИХ xHCI-контроллеров ---
// На ПК нередко 2+ контроллера (напр. чипсетный + CPU-шный). Клавиатура/мышь могут
// висеть на ВТОРОМ - поэтому инициализируем каждый. Глобали выше = "активный" контроллер;
// после настройки каждого снимаем снимок в g_hc[], а в рантайме переключаемся load/saveHc.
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
int g_nhc = 0;                    // сколько контроллеров инициализировано
int g_curHc = 0;                  // индекс активного (отражённого в глобалях) контроллера

volatile int g_stage = 0;         // отладка: докуда дошли
volatile int g_cfgTotal = 0;      // отладка: длина последнего дескриптора конфигурации
volatile int g_reports = 0;       // отладка: сколько отчётов получено от устройств
volatile int g_anyEvents = 0;     // отладка: сколько ВСЕГО событий получено контроллером
volatile u32 g_evType[64] = {};   // отладка: гистограмма типов событий (32=Transfer, 34=PortStatus)
volatile int g_lastCC = -1;       // отладка: код завершения последнего transfer-события
volatile int g_lastUnmatched = 0; // отладка: transfer-события, не попавшие ни в одно int-кольцо
inline void stageAt(int s) { if (s > g_stage) g_stage = s; }

// Снять/восстановить состояние контроллера в глобали (для работы с несколькими xHCI).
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

// --- Журнал отладки (показывается в окне "USB-отладка") ---
char g_log[6144]; u32 g_logLen = 0;
void dputc(char c) {
    if (g_logLen >= sizeof(g_log) - 1) {                 // переполнение - сдвинуть
        for (u32 i = 2048; i < g_logLen; ++i) g_log[i - 2048] = g_log[i];
        g_logLen -= 2048;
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
    u64 hz = pit::hz() ? pit::hz() : 100;
    u64 t = pit::ticks(), need = (ms * hz) / 1000 + 1;
    while (pit::ticks() - t < need) asm volatile("pause");
}

void* dma() { u64 p = pmm::alloc(); void* v = pmm::phys2virt(p); memset(v, 0, 4096); return v; }
u64 virt2phys(void* v) { return reinterpret_cast<u64>(v) - pmm::hhdm(); }

void ringInit(Ring& r) {
    void* v = dma();
    r.trb = reinterpret_cast<Trb*>(v);
    r.phys = virt2phys(v);
    r.enq = 0; r.cycle = 1;
    r.trb[RING - 1].param = r.phys;                       // Link -> начало
    r.trb[RING - 1].control = (6u << 10) | (1u << 1);     // тип Link, Toggle Cycle
}
// Вернуть физ. адрес помещённого TRB (для сопоставления с событием).
u64 ringPush(Ring& r, u64 param, u32 status, u32 control) {
    Trb* t = &r.trb[r.enq];
    u64 phys = r.phys + (u64)r.enq * sizeof(Trb);
    t->param = param; t->status = status;
    t->control = (control & ~1u) | r.cycle;
    if (++r.enq == RING - 1) {
        r.trb[RING - 1].control = (6u << 10) | (1u << 1) | r.cycle;
        r.enq = 0; r.cycle ^= 1;
    }
    return phys;
}

void handleXfer(int c, const Trb& ev, int cc);      // определён ниже

// Ждать событие типа wantType (0 = любое), пропуская прочие (например, Port Status
// Change). wantTrb != 0 - ждать событие ИМЕННО от этого TRB: во время
// переэнумерации по кольцу летят отчёты уже работающей мыши, и без этой проверки
// первый же её отчёт принимался за ответ на control-запрос.
// Чужие transfer-события не выбрасываем, а доставляем: иначе кольцо эндпойнта
// остаётся без запроса и устройство ввода немеет насовсем.
// Возвращает completion code (1 = успех, 0 = таймаут), заполняет out.
int waitEvent(Trb* out, u64 timeoutMs, int wantType, u64 wantTrb = 0) {
    u64 hz = pit::hz() ? pit::hz() : 100, t0 = pit::ticks(), lim = (timeoutMs * hz) / 1000 + 1;
    for (;;) {
        Trb* e = &g_evt[g_evtDeq];
        if ((e->control & 1) == g_evtCcs) {
            Trb cur = *e;
            g_anyEvents = g_anyEvents + 1;
            if (++g_evtDeq == RING) { g_evtDeq = 0; g_evtCcs ^= 1; }
            wr64(g_rt, 0x20 + 0x18, (g_evtPhys + (u64)g_evtDeq * sizeof(Trb)) | (1u << 3));
            int type = (cur.control >> 10) & 0x3F;
            g_evType[type & 63] = g_evType[type & 63] + 1;
            int cc = (cur.status >> 24) & 0xFF;
            if ((wantType == 0 || type == wantType) && (!wantTrb || cur.param == wantTrb)) {
                *out = cur; return cc;
            }
            if (type == 32) handleXfer(g_curHc, cur, cc);   // чужой отчёт HID - доставить
            continue;   // не наше - читаем дальше
        }
        if (pit::ticks() - t0 > lim) return 0;
        asm volatile("pause");
    }
}

// Передать владение контроллером от BIOS/UEFI к ОС (USBLEGSUP).
void biosHandoff() {
    u32 hcc1 = rd(g_cap, 0x10);
    u64 off = (u64)((hcc1 >> 16) & 0xFFFF) * 4;
    while (off) {
        u32 cap = rd(g_cap, off);
        if ((cap & 0xFF) == 1) {                       // USB Legacy Support
            wr(g_cap, off, cap | (1u << 24));          // OS-owned
            for (int i = 0; i < 200; ++i) {
                if (!(rd(g_cap, off) & (1u << 16))) break;   // ждём сброса BIOS-owned
                msleep(2);
            }
            wr(g_cap, off + 4, 0);                      // отключить SMI (USBLEGCTLSTS)
            break;
        }
        u8 next = (cap >> 8) & 0xFF;
        if (!next) break;
        off += (u64)next * 4;
    }
}

void ringDoorbell(u32 slot, u32 target) { g_db[slot] = target; }

// ---- Устройство HID ----
struct Dev {
    bool used = false;
    int slot = 0;
    int type = 0;          // 1 = клавиатура, 2 = мышь
    int epDci = 0;         // DCI interrupt-IN эндпойнта
    Ring epRing;           // кольцо EP0 (control)
    Ring intRing;          // кольцо interrupt-IN
    u8* report = nullptr;  // буфер отчёта
    u64 reportPhys = 0;
    int reportLen = 8;
    u8* devctx = nullptr;
    u8* inctx = nullptr;
    u8* ctrlbuf = nullptr;
    u64 ctrlPhys = 0;
    int resetTries = 0;    // сколько раз пытались поднять эндпойнт из Halt
    int hc = 0;            // индекс xHCI-контроллера, к которому относится устройство
    int rootPort = 0;      // корневой порт: по нему узнаём, что устройство выдернули
    bool input = false;    // подтверждённое устройство ввода (клава/мышь) - иначе НЕ инжектим
    int reportCount = 0;   // отладка: сколько отчётов получено именно от этого устройства
    // Разобранная раскладка отчёта мыши (report-протокол) - битовые смещения полей.
    bool mouseLayout = false;
    int reportId = 0;      // 0 = нет report ID; иначе первый байт отчёта = reportId
    int xBit = 0, xSize = 0, yBit = 0, ySize = 0, wBit = 0, wSize = 0, btnBit = 0;
};
Dev g_dev[8];
int g_ndev = 0;
bool g_mscAnnounced = false;         // о найденной флешке оболочке уже сказали

// ---- USB Mass Storage (BOT + SCSI) - один накопитель (загрузочная флешка) ----
struct Msc {
    bool present = false;
    int  hc = 0, slot = 0;
    int  rootPort = 0;               // чтобы понять, что выдернули именно её
    int  inDci = 0, outDci = 0;
    Ring inRing, outRing;
    u8*  data = nullptr;  u64 dataPhys = 0;   // DMA-буфер данных (4 КиБ)
    u8*  cbw  = nullptr;  u64 cbwPhys  = 0;   // CBW (31 байт)
    u8*  csw  = nullptr;  u64 cswPhys  = 0;   // CSW (13 байт)
    u32  tag = 1;
    u64  blocks = 0; u32 blockSize = 512;
};
Msc g_msc;
Dev g_mscDev;                      // персистентная копия устройства-накопителя (для control)

bool g_inited = false;             // init() уже выполнен (initSync ИЛИ поток)
int  g_ownerTid = -1;              // поток-владелец USB-передач (-1 = выполнять на вызывающем)

// Кросс-потоковая очередь на один запрос (blk с GUI-потока -> обслуживает xhci-поток).
volatile int  g_reqState = 0;      // 0 idle, 1 pending, 2 done, 3 error
volatile u32  g_reqLba = 0;
volatile u32  g_reqCount = 0;
volatile int  g_reqWrite = 0;
volatile int  g_reqLock = 0;       // спин-лок на единственный слот очереди
u8*           g_reqBuf = nullptr;

inline int xchg(volatile int* p, int v) { asm volatile("xchg %0,%1" : "+r"(v), "+m"(*p)); return v; }

void setupMsc(Dev& d, int rootPort, u32 route, int parentSlot, int parentPort, u32 speed,
              int bulkIn, int bulkInMps, int bulkOut, int bulkOutMps);

// Управляющая передача на EP0.
bool control(Dev& d, u8 rt_, u8 req, u16 val, u16 idx, u16 len, bool in) {
    u8 setup[8] = { rt_, req, (u8)val, (u8)(val >> 8), (u8)idx, (u8)(idx >> 8), (u8)len, (u8)(len >> 8) };
    u64 sp; memcpy(&sp, setup, 8);
    u32 trt = len ? (in ? 3u : 2u) : 0u;
    ringPush(d.epRing, sp, 8, (2u << 10) | (1u << 6) | (trt << 16));        // Setup
    if (len) ringPush(d.epRing, d.ctrlPhys, len, (3u << 10) | (in ? (1u << 16) : 0)); // Data
    u64 stTrb = ringPush(d.epRing, 0, 0, (4u << 10) | (((len && in) ? 0u : 1u) << 16) | (1u << 5)); // Status, IOC
    ringDoorbell(d.slot, 1);
    Trb ev;
    return waitEvent(&ev, 500, 32, stTrb) == 1;   // Transfer Event именно нашего TRB
}

u32 portSpeedToMps(u32 speed) {
    switch (speed) { case 1: return 8; case 2: return 8; case 3: return 64; case 4: return 512; default: return 64; }
}

// Достать nbits начиная с бита bitOff из буфера (LSB-first, как в HID). При sign - знаковое.
i32 getBits(const u8* data, int bitOff, int nbits, bool sign) {
    u32 v = 0;
    for (int i = 0; i < nbits && i < 32; ++i) {
        int bit = bitOff + i;
        if (data[bit >> 3] & (1 << (bit & 7))) v |= (1u << i);
    }
    if (sign && nbits < 32 && (v & (1u << (nbits - 1)))) v |= ~((1u << nbits) - 1u);  // расширение знака
    return (i32)v;
}

// Разобрать HID report-дескриптор мыши: найти битовые смещения X/Y/колеса/кнопок.
// Заполняет поля d.*Bit/*Size, d.reportId, d.mouseLayout. Возвращает true при успехе.
bool parseMouseLayout(Dev& d, const u8* rp, int len) {
    int page = 0, repSize = 0, repCount = 0, repId = 0, dataBit = 0;
    int usages[16], nUse = 0, uMin = -1;
    bool gotX = false, gotY = false, gotBtn = false;
    for (int i = 0; i < len;) {
        u8 b = rp[i];
        if (b == 0xFE) { i += 3 + (i + 1 < len ? rp[i + 1] : 0); continue; }  // long item
        int bSize = b & 3; if (bSize == 3) bSize = 4;
        int bType = (b >> 2) & 3, bTag = (b >> 4) & 0xF;
        u32 data = 0;
        for (int k = 0; k < bSize && i + 1 + k < len; ++k) data |= (u32)rp[i + 1 + k] << (8 * k);
        if (bType == 1) {                       // global
            if (bTag == 0) page = data;
            else if (bTag == 7) repSize = data;
            else if (bTag == 8) { repId = data; dataBit = 0; }   // новый report ID - данные с нуля
            else if (bTag == 9) repCount = data;
        } else if (bType == 2) {                // local
            if (bTag == 0) { if (nUse < 16) usages[nUse++] = data; }
            else if (bTag == 1) uMin = data;
        } else if (bType == 0) {                // main
            if (bTag == 8) {                    // Input
                if (repId && !d.reportId) d.reportId = repId;
                for (int f = 0; f < repCount; ++f) {
                    int u = (nUse > 0) ? usages[f < nUse ? f : nUse - 1] : (uMin >= 0 ? uMin + f : -1);
                    int fbit = dataBit + f * repSize;
                    if (page == 1 && u == 0x30) { d.xBit = fbit; d.xSize = repSize; gotX = true; }
                    else if (page == 1 && u == 0x31) { d.yBit = fbit; d.ySize = repSize; gotY = true; }
                    else if (page == 1 && u == 0x38) { d.wBit = fbit; d.wSize = repSize; }   // колесо
                    else if (page == 9 && !gotBtn) { d.btnBit = fbit; gotBtn = true; }       // кнопки
                }
                dataBit += repCount * repSize;
            }
            nUse = 0; uMin = -1;                 // локальные сбрасываются после main-элемента
        }
        i += 1 + bSize;
    }
    d.mouseLayout = gotX && gotY;
    return d.mouseLayout;
}

void enumDevice(int rootPort, u32 route, int parentSlot, int parentPort, u32 speed, int tier);
void setupHub(Dev& h, int rootPort, u32 route, u32 speed, int tier);

// Enable Slot + Address Device. Заполняет d (slot, контексты, кольцо EP0).
bool addressDevice(Dev& d, int rootPort, u32 route, int parentSlot, int parentPort, u32 speed) {
    Trb ev;
    u64 cmdPhys = ringPush(g_cmd, 0, 0, (9u << 10));        // Enable Slot
    ringDoorbell(0, 0);
    if (waitEvent(&ev, 500, 33) != 1 || ev.param != cmdPhys) return false;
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
    icc[1] = (1u << 0) | (1u << 1);                          // A0 (slot) + A1 (EP0)
    u32* sctx = reinterpret_cast<u32*>(d.inctx + g_ctxSize);
    sctx[0] = (1u << 27) | (speed << 20) | (route & 0xFFFFF);
    sctx[1] = ((u32)rootPort << 16);
    if (parentSlot && (speed == 1 || speed == 2))           // TT для FS/LS за хабом
        sctx[2] = ((u32)parentSlot & 0xFF) | (((u32)parentPort & 0xFF) << 8);
    u8* ep0 = d.inctx + g_ctxSize * 2;
    u32* e0 = reinterpret_cast<u32*>(ep0);
    e0[1] = (4u << 3) | (3u << 1) | (portSpeedToMps(speed) << 16);
    *reinterpret_cast<u64*>(ep0 + 8) = d.epRing.phys | 1;

    u64 cp = ringPush(g_cmd, virt2phys(d.inctx), 0, (11u << 10) | ((u32)slot << 24));
    ringDoorbell(0, 0);
    if (waitEvent(&ev, 500, 33) != 1 || ev.param != cp) return false;
    return true;
}

// Энумерация устройства (на корневом порту или за хабом).
void enumDevice(int rootPort, u32 route, int parentSlot, int parentPort, u32 speed, int tier) {
    if (g_ndev >= 8 || tier > 4) return;
    Dev tmp{};
    if (!addressDevice(tmp, rootPort, route, parentSlot, parentPort, speed)) {
        dputs(route ? "  [хаб] ОШИБКА адресации\n" : "ОШИБКА адресации\n");
        return;
    }
    stageAt(route == 0 ? 13 : 25);               // 25 = устройство за хабом адресовано
    dputs(route ? "  [хаб] адресовано slot " : "адресовано slot "); dnum(tmp.slot); dputc('\n');

    // Прочитать 8 байт дескриптора устройства, узнать реальный размер пакета EP0.
    if (!control(tmp, 0x80, 0x06, 0x0100, 0, 8, true)) { dputs("  ОШИБКА: dev-дескриптор\n"); return; }
    u8 mps0 = tmp.ctrlbuf[7];
    if (mps0 == 0) mps0 = 8;
    if ((u32)mps0 != portSpeedToMps(speed)) {     // обновить MPS у EP0 (Evaluate Context)
        dputs("  MPS0="); dnum(mps0); dputc('\n');
        memset(tmp.inctx, 0, 4096);
        u32* icc2 = reinterpret_cast<u32*>(tmp.inctx);
        icc2[1] = (1u << 1);                      // A1 (EP0)
        u8* ep0c = tmp.inctx + g_ctxSize * 2;
        u32* e0c = reinterpret_cast<u32*>(ep0c);
        e0c[1] = (4u << 3) | (3u << 1) | ((u32)mps0 << 16);
        *reinterpret_cast<u64*>(ep0c + 8) = tmp.epRing.phys | 1;
        Trb ev2;
        u64 ecp = ringPush(g_cmd, virt2phys(tmp.inctx), 0, (13u << 10) | ((u32)tmp.slot << 24));
        ringDoorbell(0, 0);
        waitEvent(&ev2, 500, 33); (void)ecp;
    }

    if (!control(tmp, 0x80, 0x06, 0x0200, 0, 9, true)) { dputs("  ОШИБКА: дескриптор\n"); return; }
    u8* cfg = tmp.ctrlbuf;
    int total = cfg[2] | (cfg[3] << 8);
    if (total < 9) total = 9;
    if (total > 4096) total = 4096;
    if (!control(tmp, 0x80, 0x06, 0x0200, 0, (u16)total, true)) { dputs("  ОШИБКА: полный дескриптор\n"); return; }
    g_cfgTotal = total;
    stageAt(route == 0 ? 14 : 26);               // 26 = дескриптор за хабом прочитан
    dputs("  дескриптор, len "); dnum(total); dputc('\n');

    bool inHid = false, isHub = false, curIfMsc = false, foundMsc = false;
    int hidProto = 0, epAddr = 0, epMps = 8, ifNum = 0, hidRepLen = 0, hidSub = 0;
    int curIfBoot = 0;                       // 1 = текущий интерфейс - boot (subclass 1)
    int mscIn = 0, mscInMps = 512, mscOut = 0, mscOutMps = 512;
    for (int i = 0; i + 1 < total; ) {
        u8 len = cfg[i], type = cfg[i + 1];
        if (len == 0) { i += 1; continue; }
        if (type == 0x04) {
            u8 cls = cfg[i + 5], sub = cfg[i + 6], pro = cfg[i + 7];
            inHid = (cls == 3);
            curIfBoot = (sub == 1);
            curIfMsc = (cls == 8 && sub == 6 && pro == 0x50);   // Mass Storage / SCSI / Bulk-Only
            if (curIfMsc) foundMsc = true;
            if (cls == 9) isHub = true;                      // класс Hub
            if (inHid) { hidProto = pro; ifNum = cfg[i + 2]; hidSub = sub; }
            dputs("  иф "); dnum(cfg[i + 2]); dputs(" кл="); dnum(cls);
            dputs("/"); dnum(sub); dputs(" пр="); dnum(pro); dputc('\n');
        } else if (type == 0x21 && inHid) {                  // HID class descriptor
            hidRepLen = cfg[i + 7] | (cfg[i + 8] << 8);      // длина report-дескриптора
            dputs("  HID repLen="); dnum(hidRepLen); dputc('\n');
        } else if (type == 0x05) {
            u8 ea = cfg[i + 2], attr = cfg[i + 3];
            u16 mps = cfg[i + 4] | (cfg[i + 5] << 8);
            dputs("  эп adr="); dhex(ea); dputs(" атр="); dhex(attr);
            dputs(" mps="); dnum(mps); dputc('\n');
            if (inHid && (ea & 0x80) && (attr & 3) == 3 && (!epAddr || (curIfBoot && epMps == 8))) {
                epAddr = ea & 0x0F; epMps = mps;
                if (curIfBoot) break;
            }
            if (curIfMsc && (attr & 3) == 2) {               // bulk эндпойнт MSC-интерфейса
                if (ea & 0x80) { mscIn = ea & 0x0F; mscInMps = mps; }
                else           { mscOut = ea & 0x0F; mscOutMps = mps; }
            }
        }
        i += len;
    }

    if (foundMsc && mscIn && mscOut) {
        dputs("  это USB-НАКОПИТЕЛЬ\n");
        setupMsc(tmp, rootPort, route, parentSlot, parentPort, speed, mscIn, mscInMps, mscOut, mscOutMps);
        return;
    }
    if (isHub) { dputs("  это ХАБ\n"); setupHub(tmp, rootPort, route, speed, tier); return; }
    if (!epAddr) {
        dputs("  HID-эндпойнт не найден; дамп дескриптора:\n  ");
        for (int i = 0; i < total; ++i) { dhex(cfg[i]); dputc(' '); if ((i & 15) == 15) dputs("\n  "); }
        dputc('\n');
        return;
    }
    if (route == 0) stageAt(15);

    // Это HID - сохраняем устройство.
    Dev& d = g_dev[g_ndev];
    d = tmp;
    d.hc = g_curHc;
    d.rootPort = rootPort;
    d.epDci = epAddr * 2 + 1;
    d.reportLen = (epMps > 0 && epMps <= 64) ? epMps : 8;
    ringInit(d.intRing);

    control(d, 0x00, 0x09, 1, 0, 0, false);                  // SET_CONFIG (до запросов к интерфейсу!)

    // Определить тип по HID report descriptor (Usage Page=Generic Desktop, Usage=Keyboard/Mouse).
    // ВАЖНО: читаем ПОСЛЕ SET_CONFIG - до конфигурации запрос к интерфейсу часто отклоняется.
    int detType = 0, firstPage = -1, firstUsage = -1;
    if (hidRepLen > 0 && hidRepLen <= 4096 &&
        control(d, 0x81, 0x06, 0x2200, ifNum, (u16)hidRepLen, true)) {
        const u8* rp = d.ctrlbuf; int page = 0;
        for (int i = 0; i + 1 < hidRepLen; ) {
            u8 b = rp[i];
            if (b == 0xFE) { i += 3 + rp[i + 1]; continue; }     // long item - пропустить
            u8 sz = b & 3; if (sz == 3) sz = 4;
            u8 tt = b & 0xFC;
            if (tt == 0x04) page = rp[i + 1];                    // Usage Page (global)
            else if (tt == 0x08) {                               // Usage (local)
                if (firstPage < 0) { firstPage = page; firstUsage = rp[i + 1]; }
                if (page == 1 && rp[i + 1] == 0x06) { detType = 1; break; }   // Keyboard
                if (page == 1 && rp[i + 1] == 0x02) { detType = 2; break; }   // Mouse
            }
            i += 1 + sz;
        }
        dputs("  usage page="); dnum(firstPage < 0 ? 0 : firstPage);
        dputs(" usage="); dnum(firstUsage < 0 ? 0 : firstUsage);
        dputs(" rep[0..15]: ");
        for (int i = 0; i < hidRepLen && i < 16; ++i) { dhex(d.ctrlbuf[i]); dputc(' '); }
        dputc('\n');
    }

    d.type = detType ? detType : ((hidProto == 2) ? 2 : 1);
    // Подтверждённый ввод: usage из report-дескриптора (kbd/mouse) ИЛИ boot-интерфейс с протоколом kbd/mouse.
    d.input = (detType == 1 || detType == 2) || (hidSub == 1 && (hidProto == 1 || hidProto == 2));

    // SET_PROTOCOL только подтверждённым устройствам ввода: клавиатура → Boot (простой 8-байтный
    // формат для usbReport); мышь → Report (сами разбираем X/Y/кнопки). Прочему HID не шлём.
    if (d.input) {
        if (d.type == 2) {
            control(d, 0x21, 0x0B, 1, ifNum, 0, false);                // мышь → Report Protocol
            if (parseMouseLayout(d, d.ctrlbuf, hidRepLen)) {           // разобрать X/Y/кнопки
                dputs("  мышь X@"); dnum(d.xBit); dputc('/'); dnum(d.xSize);
                dputs(" Y@"); dnum(d.yBit); dputc('/'); dnum(d.ySize);
                dputs(" btn@"); dnum(d.btnBit); dputs(" id="); dnum(d.reportId); dputc('\n');
            } else dputs("  мышь: раскладку не разобрал (фолбэк на boot)\n");
        } else {
            control(d, 0x21, 0x0B, 0, ifNum, 0, false);                // клавиатура → Boot Protocol
        }
        control(d, 0x21, 0x0A, 0, ifNum, 0, false);                    // SET_IDLE 0 - отчёт при изменении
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
    ec[1] = (7u << 3) | (3u << 1) | ((u32)epMps << 16);   // тип Interrupt IN, CErr=3, MPS
    ec[0] = (3u << 16);                                    // Interval
    ec[4] = (u32)epMps | ((u32)epMps << 16);              // Average TRB Length + Max ESIT Payload
    *reinterpret_cast<u64*>(epc + 8) = d.intRing.phys | 1;

    Trb ev;
    u64 cp2 = ringPush(g_cmd, virt2phys(d.inctx), 0, (12u << 10) | ((u32)d.slot << 24));
    ringDoorbell(0, 0);
    if (waitEvent(&ev, 500, 33) != 1 || ev.param != cp2) return;

    d.report = d.ctrlbuf; d.reportPhys = d.ctrlPhys; d.used = true;
    ++g_ndev;
    stageAt(30);                                             // HID добавлен (в т.ч. за хабом)
    dputs(d.type == 1 ? "  >>> КЛАВИАТУРА подключена!\n" : "  >>> МЫШЬ подключена!\n");

    ringPush(d.intRing, d.reportPhys, d.reportLen, (1u << 10) | (1u << 5) | (1u << 2)); // Normal, IOC, ISP
    ringDoorbell(d.slot, d.epDci);

    // Диагностика: состояние interrupt-эндпойнта в device context (1 = Running).
    u32* epout = reinterpret_cast<u32*>(d.devctx + g_ctxSize * d.epDci);
    dputs("  EP dci="); dnum((u64)d.epDci);
    dputs(" mps="); dnum((u64)epMps);
    dputs(" состояние="); dnum((u64)(epout[0] & 0x7)); dputc('\n');
}

// Настроить хаб и опросить его порты.
void setupHub(Dev& h, int rootPort, u32 route, u32 speed, int tier) {
    Trb ev;
    stageAt(20);
    control(h, 0x00, 0x09, 1, 0, 0, false);                  // SET_CONFIG
    if (!control(h, 0xA0, 0x06, 0x2900, 0, 8, true)) return; // hub descriptor
    int nports = h.ctrlbuf[2];
    int pwrGood = (int)h.ctrlbuf[5] * 2;
    if (nports < 1 || nports > 15) { dputs("ХАБ: плохой дескриптор\n"); return; }
    stageAt(21);
    dputs("ХАБ: портов "); dnum(nports); dputc('\n');

    // Установить в slot context флаг Hub и число портов (Configure Endpoint -
    // именно она обновляет эти поля; Evaluate Context их НЕ трогает).
    memset(h.inctx, 0, 4096);
    u32* icc = reinterpret_cast<u32*>(h.inctx);
    icc[1] = (1u << 0);                                      // Add A0 (slot context)
    u32* sctx = reinterpret_cast<u32*>(h.inctx + g_ctxSize);
    sctx[0] = (1u << 27) | (speed << 20) | (route & 0xFFFFF) | (1u << 26); // Hub bit
    sctx[1] = ((u32)rootPort << 16) | ((u32)nports << 24);  // root port + Number of Ports
    u64 hcp = ringPush(g_cmd, virt2phys(h.inctx), 0, (12u << 10) | ((u32)h.slot << 24)); // Configure Endpoint
    ringDoorbell(0, 0);
    if (waitEvent(&ev, 500, 33) != 1 || ev.param != hcp) { dputs("ХАБ: настройка не прошла\n"); return; }
    stageAt(22);
    dputs("ХАБ настроен, питаю порты\n");

    for (int p = 1; p <= nports; ++p) control(h, 0x23, 0x03, 8, p, 0, false); // PORT_POWER
    msleep(pwrGood > 50 ? pwrGood : 50);

    for (int p = 1; p <= nports && g_ndev < 8; ++p) {
        if (!control(h, 0xA3, 0x00, 0, p, 4, true)) { dputs("хаб-порт "); dnum(p); dputs(": GET_STATUS ошибка\n"); continue; }
        u16 st = h.ctrlbuf[0] | (h.ctrlbuf[1] << 8);
        dputs("хаб-порт "); dnum(p); dputs(": статус="); dhex(h.ctrlbuf[1]); dhex(h.ctrlbuf[0]); dputc('\n');
        if (!(st & 1)) continue;                                    // не подключено
        stageAt(23);
        dputs("хаб-порт "); dnum(p); dputs(": есть устройство\n");
        control(h, 0x23, 0x03, 4, p, 0, false);                     // PORT_RESET
        for (int i = 0; i < 20; ++i) {
            msleep(10);
            if (!control(h, 0xA3, 0x00, 0, p, 4, true)) break;
            st = h.ctrlbuf[0] | (h.ctrlbuf[1] << 8);
            if (st & 2) break;                                      // enabled
        }
        if (!(st & 2)) { dputs("хаб-порт "); dnum(p); dputs(": не включился\n"); continue; }
        u32 dspeed = (st & (1 << 10)) ? 3 : ((st & (1 << 9)) ? 2 : 1);
        control(h, 0x23, 0x01, 20, p, 0, false);                    // CLEAR C_PORT_RESET
        msleep(30);                                                 // восстановление после сброса
        stageAt(24);
        dputs("хаб-порт "); dnum(p); dputs(": сброшен, speed "); dnum(dspeed); dputc('\n');
        u32 droute = route | ((u32)p << (4 * (tier - 1)));
        int ttSlot = (speed == 3) ? h.slot : 0;                     // HS-хаб = TT для FS/LS
        enumDevice(rootPort, droute, ttSlot, p, dspeed, tier + 1);
    }
}

void setupPort(int port) {
    u64 psoff = 0x400 + (u64)(port - 1) * 0x10;
    u32 sc = rd(g_op, psoff);
    if (!(sc & 1)) return;
    stageAt(10);
    if (!(sc & (1u << 1))) {
        wr(g_op, psoff, (sc & 0x0E00C3E0) | (1u << 4));
        for (int i = 0; i < 100; ++i) { if (rd(g_op, psoff) & (1u << 1)) break; msleep(2); }
        sc = rd(g_op, psoff);
    }
    if (!(sc & (1u << 1))) return;
    stageAt(11);
    u32 speed = (sc >> 10) & 0xF;
    stageAt(12);
    dputs("корень-порт "); dnum(port); dputs(": устройство, speed "); dnum(speed); dputc('\n');
    enumDevice(port, 0, 0, 0, speed, 1);
}

// ---- очередь событий "воткнули / выдернули" для оболочки ----
// Кольцо на 8 записей: оболочка забирает их своим темпом, а драйвер никогда не
// ждёт её. Переполнение просто теряет самое старое - для уведомлений это не беда.
struct HotEvent { int type; bool attached; };      // type: 1 клава, 2 мышь, 3 накопитель
HotEvent g_hot[8];
int g_hotHead = 0, g_hotTail = 0;

void pushHot(int type, bool attached) {
    g_hot[g_hotHead] = { type, attached };
    g_hotHead = (g_hotHead + 1) & 7;
    if (g_hotHead == g_hotTail) g_hotTail = (g_hotTail + 1) & 7;   // вытеснили самое старое
}

void freePage(void* v) { if (v) pmm::free(virt2phys(v)); }

// Вернуть слот контроллеру и освободить всю память устройства. Без этого каждое
// втыкание-вытыкание съедало бы по пять страниц и по слоту.
void releaseDev(Dev& d) {
    if (d.slot) {
        Trb ev;
        u64 cp = ringPush(g_cmd, 0, 0, (10u << 10) | ((u32)d.slot << 24));   // Disable Slot
        ringDoorbell(0, 0);
        waitEvent(&ev, 200, 33, cp);
        if (g_dcbaa) g_dcbaa[d.slot] = 0;
    }
    freePage(d.epRing.trb);
    freePage(d.intRing.trb);
    freePage(d.devctx);
    freePage(d.inctx);
    freePage(d.ctrlbuf);          // d.report указывает на ту же страницу - второй раз не трогаем
    d = Dev{};
}

// Устройства, висевшие на этом корневом порту, больше не существуют.
void dropDevicesOnPort(int port) {
    for (int i = 0; i < g_ndev; ) {
        Dev& d = g_dev[i];
        if (d.hc != g_curHc || d.rootPort != port) { ++i; continue; }
        int type = d.type;
        releaseDev(d);
        for (int k = i + 1; k < g_ndev; ++k) g_dev[k - 1] = g_dev[k];
        g_dev[--g_ndev] = Dev{};
        pushHot(type, false);
        if (type == 2) {                       // ушла мышь - остались ли другие?
            bool anyMouse = false;
            for (int k = 0; k < g_ndev; ++k) if (g_dev[k].type == 2) anyMouse = true;
            if (!anyMouse) mouse::rearmAbsolute();
        }
    }
    if (g_msc.present && g_msc.hc == g_curHc && g_msc.rootPort == port) {
        g_msc.present = false;
        pushHot(3, false);
    }
}

// Просканировать корневые порты (с учётом уже просмотренных) - для hot-plug.
void scanRoots() {
    for (int p = 1; p <= g_maxPorts; ++p) {
        u64 psoff = 0x400 + (u64)(p - 1) * 0x10;
        u32 sc = rd(g_op, psoff);
        // Биты изменения (CSC и компания) сбрасываем записью единицы, иначе
        // контроллер будет бесконечно сигналить об одном и том же событии.
        if (sc & 0x00FE0000u) wr(g_op, psoff, (sc & 0x0E00C3E0) | (sc & 0x00FE0000u));
        bool conn = sc & 1;
        if (conn && !g_portDone[p]) {
            g_portDone[p] = true;
            if (g_ndev < 8) {
                int before = g_ndev;
                setupPort(p);
                for (int i = before; i < g_ndev; ++i) pushHot(g_dev[i].type, true);
                if (g_msc.present && g_msc.hc == g_curHc && g_msc.rootPort == p && !g_mscAnnounced) {
                    g_mscAnnounced = true;
                    pushHot(3, true);
                }
            }
        } else if (!conn && g_portDone[p]) {
            g_portDone[p] = false;                 // выдернули
            dropDevicesOnPort(p);
        }
    }
}

// Инициализировать ОДИН контроллер (idx = его индекс в g_hc) и просканировать его порты.
bool initOne(const pci::Device& pc, int idx) {
    g_curHc = idx;
    for (int p = 0; p < 256; ++p) g_portDone[p] = false;
    pci::enableBusMaster(pc);
    u64 bar = pci::bar(pc, 0);
    if (!bar) return false;
    g_cap = reinterpret_cast<volatile u8*>(vmm::mapMmio(bar, 0x10000));
    stageAt(1);

    u8 capLen = rd(g_cap, 0) & 0xFF;
    u32 hcs1 = rd(g_cap, 0x04);
    u32 hcc1 = rd(g_cap, 0x10);
    g_maxPorts = (hcs1 >> 24) & 0xFF;
    g_ctxSize = (hcc1 & (1u << 2)) ? 64 : 32;
    g_op = g_cap + capLen;
    g_rt = g_cap + (rd(g_cap, 0x18) & ~0x1Fu);
    g_db = reinterpret_cast<volatile u32*>(g_cap + (rd(g_cap, 0x14) & ~0x3u));

    biosHandoff();                                         // забрать контроллер у UEFI
    stageAt(2);

    // Остановка + сброс.
    wr(g_op, 0x00, rd(g_op, 0x00) & ~1u);                  // R/S=0
    for (int i = 0; i < 100; ++i) { if (rd(g_op, 0x04) & 1) break; msleep(2); } // HCH
    wr(g_op, 0x00, rd(g_op, 0x00) | (1u << 1));            // HCRST
    for (int i = 0; i < 200; ++i) { if (!(rd(g_op, 0x00) & (1u << 1)) && !(rd(g_op, 0x04) & (1u << 11))) break; msleep(2); }

    int maxSlots = hcs1 & 0xFF;
    wr(g_op, 0x38, maxSlots);                              // CONFIG.MaxSlotsEn

    g_dcbaa = reinterpret_cast<u64*>(dma());
    // Scratchpad.
    u32 hcs2 = rd(g_cap, 0x08);
    int spb = ((hcs2 >> 27) & 0x1F) | (((hcs2 >> 21) & 0x1F) << 5);
    if (spb > 0) {
        u64* arr = reinterpret_cast<u64*>(dma());
        for (int i = 0; i < spb && i < 512; ++i) arr[i] = pmm::alloc();
        g_dcbaa[0] = virt2phys(arr);
    }
    wr64(g_op, 0x30, virt2phys(g_dcbaa));                  // DCBAAP

    ringInit(g_cmd);
    wr64(g_op, 0x18, g_cmd.phys | 1);                      // CRCR | RCS

    // Событийное кольцо + ERST.
    void* ev = dma(); g_evt = reinterpret_cast<Trb*>(ev); g_evtPhys = virt2phys(ev);
    g_evtDeq = 0; g_evtCcs = 1;
    u64* erst = reinterpret_cast<u64*>(dma());
    erst[0] = g_evtPhys; erst[1] = RING;                   // сегмент: адрес | размер
    wr(g_rt, 0x20 + 0x08, 1);                              // ERSTSZ = 1
    wr64(g_rt, 0x20 + 0x18, g_evtPhys);                    // ERDP
    wr64(g_rt, 0x20 + 0x10, virt2phys(erst));             // ERSTBA
    wr(g_rt, 0x20 + 0x00, 0x2);                            // IMAN.IE = 1 (включить прерыватель 0)

    wr(g_op, 0x00, rd(g_op, 0x00) | 1u | (1u << 2));      // R/S=1 + INTE (Interrupter Enable)
    stageAt(3);
    msleep(100);

    dputs("портов всего: "); dnum((u64)g_maxPorts); dputc('\n');
    dputs("--- скан портов ---\n");
    scanRoots();
    dputs("--- скан завершён ---\n");
    saveHc(idx);                                          // снимок состояния контроллера
    return true;
}

bool init() {
    dputs("USB: ищу контроллеры xHCI...\n");
    pci::Device pcs[MAXHC];
    int n = pci::findAll(0x0C, 0x03, 0x30, pcs, MAXHC);   // USB / xHCI
    if (n == 0) { dputs("xHCI НЕ найден\n"); return false; }
    dputs("xHCI контроллеров: "); dnum((u64)n); dputc('\n');
    for (int c = 0; c < n; ++c) {
        int idx = g_nhc;                                 // следующий слот (только успешные пакуются подряд)
        dputs("=== контроллер "); dnum(idx); dputs(" ["); dhex(pcs[c].vendor >> 8); dhex(pcs[c].vendor & 0xFF);
        dputc(':'); dhex(pcs[c].device >> 8); dhex(pcs[c].device & 0xFF); dputs("] ===\n");
        if (initOne(pcs[c], idx)) g_nhc++;
    }
    return g_ndev > 0;
}

volatile int g_mainXfer = 0;       // transfer-события, полученные именно в главном цикле

// Обработать одно transfer-событие активного контроллера c: доставить отчёт + перезапустить.
void handleXfer(int c, const Trb& ev, int cc) {
    g_lastCC = cc;
    g_mainXfer = g_mainXfer + 1;
    u64 trbPhys = ev.param;
    for (int i = 0; i < g_ndev; ++i) {
        Dev& d = g_dev[i];
        if (d.hc != c) continue;
        u64 lo = d.intRing.phys, hi = lo + (u64)RING * sizeof(Trb);
        if (trbPhys < lo || trbPhys >= hi) continue;
        // 1 = Success, 13 = Short Packet (HID-отчёт короче буфера - это НОРМА на железе).
        if ((cc == 1 || cc == 13) && d.input) {
            g_reports = g_reports + 1;
            d.reportCount = d.reportCount + 1;
            const u8* r = d.report;
            if (d.type == 1) {
                keyboard::usbReport(r);                       // клавиатура: boot 8-байтный отчёт
            } else if (d.reportId && r[0] != d.reportId) {
                // чужой report ID (напр. consumer) - игнор, но кольцо всё равно перезапустим
            } else {
                int idb = d.reportId ? 8 : 0;                 // пропустить байт report ID
                i32 dx, dy, dz; bool l, rb, mid;
                if (d.mouseLayout) {                          // разобранная раскладка (12/16-бит)
                    dx = getBits(r, idb + d.xBit, d.xSize, true);
                    dy = getBits(r, idb + d.yBit, d.ySize, true);
                    // Колесо (usage 0x38) descriptor разбирал и раньше, а вот доставать
                    // его из отчёта забыли - оттого прокрутка на USB-мыши не работала
                    // вовсе, хотя wBit/wSize были заполнены.
                    dz = d.wSize ? getBits(r, idb + d.wBit, d.wSize, true) : 0;
                    int bb = idb + d.btnBit;
                    l = getBits(r, bb, 1, false); rb = getBits(r, bb + 1, 1, false); mid = getBits(r, bb + 2, 1, false);
                } else {                                      // фолбэк: boot-формат [кнопки,dx,dy,колесо]
                    dx = (i8)r[1]; dy = (i8)r[2];
                    dz = d.reportLen > 3 ? (i32)(i8)r[3] : 0;
                    l = r[0] & 1; rb = r[0] & 2; mid = r[0] & 4;
                }
                mouse::injectRel(dx, dy, dz, l, rb, mid);
            }
        }
        // Перезапустить опрос эндпойнта В ЛЮБОМ случае, иначе кольцо "зависнет".
        ringPush(d.intRing, d.reportPhys, d.reportLen, (1u << 10) | (1u << 5) | (1u << 2)); // Normal, IOC, ISP
        ringDoorbell(d.slot, d.epDci);
        return;
    }
    g_lastUnmatched = g_lastUnmatched + 1;
}

} // namespace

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
// Живое состояние interrupt-эндпойнта из device context (1=Running,2=Halted,3=Stopped,4=Error).
int devEpState(int i) {
    if (i < 0 || i >= g_ndev || !g_dev[i].devctx) return -1;
    int cs = g_hc[g_dev[i].hc].ctxSize;                  // ctxSize контроллера устройства
    u32* ep = reinterpret_cast<u32*>(g_dev[i].devctx + cs * g_dev[i].epDci);
    return ep[0] & 0x7;
}
// Один байт буфера отчёта (для живого hex-дампа).
int devReportByte(int i, int b) {
    if (i < 0 || i >= g_ndev || !g_dev[i].report || b < 0 || b >= g_dev[i].reportLen) return 0;
    return g_dev[i].report[b];
}
int devReportLen(int i) { return (i >= 0 && i < g_ndev) ? g_dev[i].reportLen : 0; }
int devInput(int i) { return (i >= 0 && i < g_ndev) ? (g_dev[i].input ? 1 : 0) : 0; }
int devHc(int i) { return (i >= 0 && i < g_ndev) ? g_dev[i].hc : 0; }
int devReports(int i) { return (i >= 0 && i < g_ndev) ? g_dev[i].reportCount : 0; }

int mainXfer() { return g_mainXfer; }

// Неблокирующая проверка событийного кольца АКТИВНОГО контроллера. Возвращает -1, если
// событий нет; иначе completion code transfer-события (тип 32), пропуская прочие типы.
int pollEvent(Trb* out) {
    for (;;) {
        Trb* e = &g_evt[g_evtDeq];
        if ((e->control & 1) != g_evtCcs) return -1;
        Trb cur = *e;
        g_anyEvents = g_anyEvents + 1;
        if (++g_evtDeq == RING) { g_evtDeq = 0; g_evtCcs ^= 1; }
        wr64(g_rt, 0x20 + 0x18, (g_evtPhys + (u64)g_evtDeq * sizeof(Trb)) | (1u << 3));
        int type = (cur.control >> 10) & 0x3F;
        g_evType[type & 63] = g_evType[type & 63] + 1;
        if (type == 32) { *out = cur; return (cur.status >> 24) & 0xFF; }
        // прочие типы (Port Status Change и т.п.) - пропускаем
    }
}

// Поднять interrupt-эндпойнт из состояния Halted: Reset Endpoint + Set TR Dequeue + новый запрос.
void resetEp(Dev& d) {
    Trb ev;
    ringPush(g_cmd, 0, 0, (14u << 10) | ((u32)d.epDci << 16) | ((u32)d.slot << 24));   // Reset Endpoint
    ringDoorbell(0, 0);
    waitEvent(&ev, 200, 33);
    u64 deq = d.intRing.phys + (u64)d.intRing.enq * sizeof(Trb);
    ringPush(g_cmd, deq | d.intRing.cycle, 0, (16u << 10) | ((u32)d.epDci << 16) | ((u32)d.slot << 24)); // Set TR Dequeue
    ringDoorbell(0, 0);
    waitEvent(&ev, 200, 33);
    ringPush(d.intRing, d.reportPhys, d.reportLen, (1u << 10) | (1u << 5) | (1u << 2));
    ringDoorbell(d.slot, d.epDci);
}

// ---- USB Mass Storage: bulk-передача + BOT + SCSI ----

// Одна bulk-передача (Normal TRB) на текущем контроллере. Ждём событие ИМЕННО нашего TRB
// (по param); чужие transfer-события (HID клавы/мыши) попутно доставляем через handleXfer,
// чтобы ввод не "зависал" во время долгих обменов с флешкой. Возвращает completion code.
int bulkXfer(Ring& ring, int dci, u64 dataPhys, u32 len) {
    u64 trb = ringPush(ring, dataPhys, len, (1u << 10) | (1u << 5));   // Normal, IOC
    ringDoorbell(g_msc.slot, dci);
    u64 hz = pit::hz() ? pit::hz() : 100, t0 = pit::ticks(), lim = (5000 * hz) / 1000 + 1;
    for (;;) {
        Trb* e = &g_evt[g_evtDeq];
        if ((e->control & 1) == g_evtCcs) {
            Trb cur = *e;
            g_anyEvents = g_anyEvents + 1;
            if (++g_evtDeq == RING) { g_evtDeq = 0; g_evtCcs ^= 1; }
            wr64(g_rt, 0x20 + 0x18, (g_evtPhys + (u64)g_evtDeq * sizeof(Trb)) | (1u << 3));
            int type = (cur.control >> 10) & 0x3F;
            g_evType[type & 63] = g_evType[type & 63] + 1;
            if (type == 32) {
                int cc = (cur.status >> 24) & 0xFF;
                if (cur.param == trb) return cc;          // наш bulk
                handleXfer(g_msc.hc, cur, cc);            // чужое (HID) - доставить и перезапустить
            }
            continue;
        }
        if (pit::ticks() - t0 > lim) return -1;           // таймаут
        asm volatile("pause");
    }
}

// Bulk-Only Transport: CBW -> [данные] -> CSW. dataLen байт лежат в g_msc.data.
// dirIn: 1 = чтение (данные IN), 0 = запись (данные OUT). true при status=0 (passed).
bool botCmd(const u8* cdb, int cdbLen, u32 dataLen, int dirIn) {
    u8* c = g_msc.cbw;
    memset(c, 0, 31);
    u32 tag = g_msc.tag++;
    c[0] = 'U'; c[1] = 'S'; c[2] = 'B'; c[3] = 'C';       // dCBWSignature 0x43425355
    c[4] = (u8)tag; c[5] = (u8)(tag >> 8); c[6] = (u8)(tag >> 16); c[7] = (u8)(tag >> 24);
    c[8] = (u8)dataLen; c[9] = (u8)(dataLen >> 8); c[10] = (u8)(dataLen >> 16); c[11] = (u8)(dataLen >> 24);
    c[12] = dirIn ? 0x80 : 0x00;                          // bmCBWFlags: IN
    c[13] = 0;                                            // LUN 0
    c[14] = (u8)cdbLen;
    for (int i = 0; i < cdbLen && i < 16; ++i) c[15 + i] = cdb[i];

    if (bulkXfer(g_msc.outRing, g_msc.outDci, g_msc.cbwPhys, 31) < 0) return false;    // CBW
    if (dataLen) {
        int cc = dirIn ? bulkXfer(g_msc.inRing, g_msc.inDci, g_msc.dataPhys, dataLen)
                       : bulkXfer(g_msc.outRing, g_msc.outDci, g_msc.dataPhys, dataLen);
        if (cc < 0) return false;
    }
    int cc = bulkXfer(g_msc.inRing, g_msc.inDci, g_msc.cswPhys, 13);                   // CSW
    if (cc < 0) return false;
    u8* s = g_msc.csw;
    if (s[0] != 'U' || s[1] != 'S' || s[2] != 'B' || s[3] != 'S') return false;        // dCSWSignature
    u32 rtag = s[4] | (s[5] << 8) | (s[6] << 16) | ((u32)s[7] << 24);
    if (rtag != tag) return false;
    return s[12] == 0;                                    // bCSWStatus: 0 = passed
}

bool scsiTestUnitReady() { u8 cdb[6] = {0, 0, 0, 0, 0, 0}; return botCmd(cdb, 6, 0, 1); }

bool scsiReadCapacity() {
    u8 cdb[10] = {0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    if (!botCmd(cdb, 10, 8, 1)) return false;
    u8* r = g_msc.data;
    u32 lastLba = ((u32)r[0] << 24) | ((u32)r[1] << 16) | ((u32)r[2] << 8) | r[3];
    u32 bs = ((u32)r[4] << 24) | ((u32)r[5] << 16) | ((u32)r[6] << 8) | r[7];
    g_msc.blocks = (u64)lastLba + 1;
    g_msc.blockSize = bs ? bs : 512;
    return true;
}

// READ(10)/WRITE(10) на n блоков (n*512 байт через g_msc.data, n<=8).
bool scsiRW(u32 lba, u32 n, bool write) {
    u8 op = write ? 0x2A : 0x28;
    u8 cdb[10] = { op, 0, (u8)(lba >> 24), (u8)(lba >> 16), (u8)(lba >> 8), (u8)lba,
                   0, (u8)(n >> 8), (u8)n, 0 };
    return botCmd(cdb, 10, n * 512, write ? 0 : 1);
}

// Прямой обмен (ТОЛЬКО на потоке-владельце): чтение/запись count секторов чанками по 8.
bool usbTransfer(u32 lba, u8* buf, u32 count, bool write) {
    if (!g_msc.present || g_msc.blockSize != 512) return false;
    loadHc(g_msc.hc);
    while (count) {
        u32 n = count > 8 ? 8 : count;
        if (write) {
            memcpy(g_msc.data, buf, n * 512);
            if (!scsiRW(lba, n, true)) return false;
        } else {
            if (!scsiRW(lba, n, false)) return false;
            memcpy(buf, g_msc.data, n * 512);
        }
        lba += n; buf += n * 512; count -= n;
    }
    return true;
}

// Точка входа для blk: на потоке-владельце - напрямую, иначе - через очередь.
bool usbRW(u32 lba, u8* buf, u32 count, bool write) {
    if (!g_msc.present) return false;
    if (g_ownerTid < 0 || sched::current() == g_ownerTid) return usbTransfer(lba, buf, count, write);
    while (xchg(&g_reqLock, 1)) asm volatile("pause");           // занять слот очереди
    g_reqLba = lba; g_reqCount = count; g_reqWrite = write ? 1 : 0; g_reqBuf = buf;
    asm volatile("" ::: "memory");
    g_reqState = 1;                                              // отдать xhci-потоку
    while (g_reqState == 1) asm volatile("pause");
    bool ok = (g_reqState == 2);
    g_reqState = 0;
    g_reqLock = 0;
    return ok;
}

// Настроить USB-накопитель: Configure Endpoint для обоих bulk-эндпойнтов + SCSI-инициализация.
// В анонимном namespace - чтобы совпасть с форвард-объявлением, которое видит enumDevice.
namespace {
void setupMsc(Dev& d, int rootPort, u32 route, int parentSlot, int parentPort, u32 speed,
              int bulkIn, int bulkInMps, int bulkOut, int bulkOutMps) {
    if (g_msc.present) return;                                   // поддерживаем один накопитель
    g_mscDev = d;
    Dev& dev = g_mscDev;
    int inDci = bulkIn * 2 + 1, outDci = bulkOut * 2 + 0;
    ringInit(g_msc.inRing);
    ringInit(g_msc.outRing);

    control(dev, 0x00, 0x09, 1, 0, 0, false);                   // SET_CONFIG (до Configure Endpoint)

    memset(dev.inctx, 0, 4096);
    u32* icc = reinterpret_cast<u32*>(dev.inctx);
    icc[1] = (1u << 0) | (1u << inDci) | (1u << outDci);         // A0 + оба bulk-эндпойнта
    u32* sctx = reinterpret_cast<u32*>(dev.inctx + g_ctxSize);
    int maxDci = inDci > outDci ? inDci : outDci;
    sctx[0] = ((u32)maxDci << 27) | (speed << 20) | (route & 0xFFFFF);
    sctx[1] = ((u32)rootPort << 16);
    if (parentSlot && (speed == 1 || speed == 2))
        sctx[2] = ((u32)parentSlot & 0xFF) | (((u32)parentPort & 0xFF) << 8);
    u32* ei = reinterpret_cast<u32*>(dev.inctx + g_ctxSize * (inDci + 1));
    ei[1] = (6u << 3) | (3u << 1) | ((u32)bulkInMps << 16);      // тип 6 = Bulk IN
    ei[4] = (u32)bulkInMps;
    *reinterpret_cast<u64*>(reinterpret_cast<u8*>(ei) + 8) = g_msc.inRing.phys | 1;
    u32* eo = reinterpret_cast<u32*>(dev.inctx + g_ctxSize * (outDci + 1));
    eo[1] = (2u << 3) | (3u << 1) | ((u32)bulkOutMps << 16);     // тип 2 = Bulk OUT
    eo[4] = (u32)bulkOutMps;
    *reinterpret_cast<u64*>(reinterpret_cast<u8*>(eo) + 8) = g_msc.outRing.phys | 1;

    Trb ev;
    u64 cp = ringPush(g_cmd, virt2phys(dev.inctx), 0, (12u << 10) | ((u32)dev.slot << 24));
    ringDoorbell(0, 0);
    if (waitEvent(&ev, 500, 33) != 1 || ev.param != cp) { dputs("  MSC: Configure EP не прошла\n"); return; }

    g_msc.data = reinterpret_cast<u8*>(dma()); g_msc.dataPhys = virt2phys(g_msc.data);
    g_msc.cbw  = reinterpret_cast<u8*>(dma()); g_msc.cbwPhys  = virt2phys(g_msc.cbw);
    g_msc.csw  = reinterpret_cast<u8*>(dma()); g_msc.cswPhys  = virt2phys(g_msc.csw);
    g_msc.hc = g_curHc; g_msc.slot = dev.slot; g_msc.rootPort = rootPort;
    g_msc.inDci = inDci; g_msc.outDci = outDci;

    for (int i = 0; i < 4; ++i) { scsiTestUnitReady(); msleep(30); }   // дать устройству "раскрутиться"
    if (!scsiReadCapacity()) { dputs("  MSC: READ CAPACITY не прошла\n"); return; }
    if (g_msc.blockSize != 512) { dputs("  MSC: размер блока != 512, не поддержан\n"); return; }
    g_msc.present = true;
    dputs("  >>> USB-НАКОПИТЕЛЬ готов, блоков "); dnum(g_msc.blocks);
    dputs(" по "); dnum(g_msc.blockSize); dputs(" байт\n");
}
} // namespace (setupMsc)

[[noreturn]] void thread() {
    if (!g_inited) { init(); g_inited = true; }
    g_ownerTid = sched::current();                       // отныне USB-передачи - через очередь
    u64 lastScan = pit::ticks();
    for (;;) {
        // Обслужить запрос blk с другого потока (сохранение/чтение ФС на флешке).
        if (g_reqState == 1) {
            bool ok = usbTransfer(g_reqLba, g_reqBuf, g_reqCount, g_reqWrite != 0);
            g_reqState = ok ? 2 : 3;
            continue;
        }
        // Пере-сканируем порты ПОСТОЯННО, а не только пока устройств нет: иначе
        // выдернутое обратно устройство система уже не замечала.
        {
            u64 hz = pit::hz() ? pit::hz() : 100;
            u64 period = g_ndev ? hz / 3 : hz;        // с устройствами реже: скан не бесплатный
            if (pit::ticks() - lastScan > period) {
                lastScan = pit::ticks();
                for (int c = 0; c < g_nhc; ++c) { loadHc(c); scanRoots(); saveHc(c); }
            }
        }
        if (g_ndev == 0) {
            msleep(g_msc.present ? 5 : 100);   // с флешкой - короткий сон (быстрый отклик очереди)
            continue;
        }
        // Опрашиваем КАЖДЫЙ контроллер по очереди (у каждого своё событийное кольцо).
        bool any = false;
        for (int c = 0; c < g_nhc; ++c) {
            loadHc(c);
            // Поднять эндпойнты этого контроллера, упавшие в Halt (Stall на железе).
            for (int i = 0; i < g_ndev; ++i) {
                Dev& d = g_dev[i];
                if (d.hc != c) continue;
                u32* ep = reinterpret_cast<u32*>(d.devctx + g_ctxSize * d.epDci);
                if ((ep[0] & 0x7) == 2 && d.resetTries < 5) { d.resetTries++; resetEp(d); }
            }
            // Выгребаем кольцо ДО КОНЦА. Раньше за проход снималось ровно одно
            // событие, и отчёты мыши уходили в GUI пачками по одному на квант
            // планировщика - курсор от этого дёргался. Ограничение сверху есть
            // только чтобы поток гарантированно отпустил остальных.
            Trb ev;
            for (int guard = 0; guard < 64; ++guard) {
                int cc = pollEvent(&ev);
                if (cc < 0) break;
                handleXfer(c, ev, cc);
                any = true;
            }
            saveHc(c);                                 // сохранить продвинутый указатель кольца
        }
        if (!any) msleep(1);                            // событий нет - короткая пауза
    }
}

// Синхронная инициализация (вызывается на этапе загрузки до планировщика): энумерация
// контроллеров/устройств, включая USB-накопитель. Требует включённых прерываний (для PIT).
void initSync() { if (!g_inited) { init(); g_inited = true; } }

bool usbDiskPresent() { return g_msc.present; }

// Забрать очередное событие "воткнули / выдернули". false - очередь пуста.
bool pollHotplug(int& type, bool& attached) {
    if (g_hotTail == g_hotHead) return false;
    type = g_hot[g_hotTail].type;
    attached = g_hot[g_hotTail].attached;
    g_hotTail = (g_hotTail + 1) & 7;
    return true;
}
bool usbRead (u32 lba, void* buf, u32 count)       { return usbRW(lba, reinterpret_cast<u8*>(buf), count, false); }
bool usbWrite(u32 lba, const void* buf, u32 count) { return usbRW(lba, reinterpret_cast<u8*>(const_cast<void*>(buf)), count, true); }
u64  usbBlocks() { return g_msc.blocks; }

} // namespace yvak::xhci
