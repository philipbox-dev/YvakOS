// ЫвакОС - реализация управления питанием (см. power.hpp).

#include "power.hpp"
#include "io.h"
#include "mem/pmm.hpp"
#include "lib/string.h"
#include "cpu/pit.hpp"
#include "lib/klog.hpp"
#include "drivers/nvme.hpp"
#include "drivers/hda.hpp"
#include "acpi/acpi.hpp"
#include "ui/splash.hpp"

namespace yvak::power {
using namespace yvak;

namespace {
u16  g_pm1aCnt = 0, g_pm1bCnt = 0, g_pm1aEvt = 0;
constexpr u16 PWRBTN_STS = 1u << 8;
u16  g_slpTypA = 0, g_slpTypB = 0;
u16  g_pmTmr = 0;
u32  g_pmBits = 24;
bool g_acpiReady = false;
u16 g_sci = 0;
u16 g_gpe0 = 0;
u8 g_gpe0Len = 0;
u16 g_smiCmd = 0;
u8 g_acpiEnable = 0;
constexpr u16 SCI_EN = 1;              // в PM1_CNT: событиями ведает система, а не прошивка
constexpr int MODE_WAIT_MS = 1000;
enum AcpiMode { MODE_NONE, MODE_ALREADY, MODE_ENTERED, MODE_REFUSED };
AcpiMode g_mode = MODE_NONE;
// Очередь по кругу: индексы берём по модулю. Раньше u8 бежал до 255 при 32 местах, и опрос
// 20 раз в секунду вылезал за массив уже через пару секунд (паника "интерфейс" на стенде).
constexpr u8 SCI_Q = 32;
SciEvent g_sciQ[SCI_Q];
volatile u8 g_sciHead = 0, g_sciTail = 0;

u32 rd32(const u8* p) { return p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
u64 rd64(const u8* p) { return (u64)rd32(p) | ((u64)rd32(p + 4) << 32); }
bool sig4(const u8* p, const char* s) { return p[0] == s[0] && p[1] == s[1] && p[2] == s[2] && p[3] == s[3]; }

constexpr u64 ADDR_MASK = 0x000FFFFFFFFFF000ULL;
constexpr u64 P_PRESENT = 1, P_RW = 2;
constexpr u64 SCRATCH_BASE = 0xFFFFFF0000000000ULL;
u64 g_scratchPage = 0;

u64  readCr3() { u64 v; asm volatile("mov %%cr3, %0" : "=r"(v)); return v; }
void invlpg(u64 v) { asm volatile("invlpg (%0)" :: "r"(v) : "memory"); }

u64* ensurePT(u64* table, u64 idx) {
    if (!(table[idx] & P_PRESENT)) {
        u64 frame = pmm::alloc();
        memset(pmm::phys2virt(frame), 0, 4096);
        table[idx] = frame | P_PRESENT | P_RW;
    }
    return reinterpret_cast<u64*>(pmm::phys2virt(table[idx] & ADDR_MASK));
}
void mapPage(u64 va, u64 pa, u64 attrs = 0) {
    u64* pml4 = reinterpret_cast<u64*>(pmm::phys2virt(readCr3() & ADDR_MASK));
    u64* pdpt = ensurePT(pml4, (va >> 39) & 0x1FF);
    u64* pd   = ensurePT(pdpt, (va >> 30) & 0x1FF);
    u64* pt   = ensurePT(pd,   (va >> 21) & 0x1FF);
    pt[(va >> 12) & 0x1FF] = (pa & ADDR_MASK) | P_PRESENT | P_RW | attrs;
    invlpg(va);
}

const u8* mapPhys(u64 pa, u64 len) {
    u64 off = pa & 0xFFF, first = pa & ~0xFFFULL;
    u64 pages = (off + len + 0xFFF) / 0x1000;
    u64 base = SCRATCH_BASE + (g_scratchPage << 12);
    for (u64 i = 0; i < pages; ++i) mapPage(base + (i << 12), first + (i << 12));
    g_scratchPage += pages;
    return reinterpret_cast<const u8*>(base + off);
}

// Для uACPI: тот же окно адресов, но без кэша (там бывают регистры устройств).
// Повторные просьбы о тех же страницах берут прежнее отображение.
constexpr u64 P_PWT = 1u << 3, P_PCD = 1u << 4;
struct AcpiMap { u64 first, pages, va; };
constexpr int ACPI_MAPS = 256;
AcpiMap g_acpiMaps[ACPI_MAPS];
int g_nAcpiMaps = 0;
u64 g_rsdpPhys = 0;
bool g_handedOver = false;
volatile bool g_buttonFlag = false;

const u8* mapTable(u64 pa) {
    const u8* t = mapPhys(pa, 64);
    u32 len = rd32(t + 4);
    if (len < 36 || len > 0x20000) return nullptr;
    return mapPhys(pa, len);
}

void parseS5(u64 dsdtPa) {
    const u8* dsdt = mapTable(dsdtPa);
    if (!dsdt) return;
    u32 len = rd32(dsdt + 4);
    const u8* p = dsdt + 36;
    const u8* end = dsdt + len - 4;
    for (; p < end; ++p) {
        if (p[0] == '_' && p[1] == 'S' && p[2] == '5' && p[3] == '_') {
            bool okPrefix = (p[-1] == 0x08) || (p[-2] == 0x08 && p[-1] == '\\');
            if (!okPrefix || p[4] != 0x12) continue;
            const u8* q = p + 5;
            q += ((*q & 0xC0) >> 6) + 2;
            if (*q == 0x0A) ++q;
            g_slpTypA = (u16)(*q++ << 10);
            if (*q == 0x0A) ++q;
            g_slpTypB = (u16)(*q << 10);
            g_acpiReady = (g_pm1aCnt != 0);
            return;
        }
    }
}

void parseFadt(u64 fadtPa) {
    const u8* fadt = mapTable(fadtPa);
    if (!fadt) return;
    u32 len = rd32(fadt + 4);
    if (len >= 48) g_sci = (u16)(fadt[46] | ((u16)fadt[47] << 8));
    g_pm1aEvt = (u16)rd32(fadt + 56);
    if (g_pm1aEvt) io::outw(g_pm1aEvt, PWRBTN_STS);     // нажатие, которым компьютер включили
    // Разрешение кнопки (PWRBTN_EN в PM1_EN, вторая половина блока PM1_EVT). Без него
    // часть машин (и QEMU) флаг нажатия не ставит. SCI у нас замаскировано, мы опрашиваем.
    u8 evtLen = len > 88 ? fadt[88] : 4;
    if (g_pm1aEvt && evtLen >= 4) {
        u16 en = (u16)(g_pm1aEvt + evtLen / 2);
        io::outw(en, (u16)(io::inw(en) | PWRBTN_STS));
    }
    g_smiCmd = (u16)rd32(fadt + 48);
    g_acpiEnable = fadt[52];
    g_pm1aCnt = (u16)rd32(fadt + 64);
    g_pm1bCnt = (u16)rd32(fadt + 68);
    g_pmTmr = (u16)rd32(fadt + 76);
    if (len >= 93) {
        g_gpe0 = (u16)rd32(fadt + 80);
        g_gpe0Len = fadt[92];
    }
    if (len >= 112 + 4 && (rd32(fadt + 112) & (1u << 8))) g_pmBits = 32;
    // X_PM_TMR_BLK: адрес в пространстве портов (тип 1) главнее старого поля.
    if (len >= 208 + 12 && fadt[208] == 1) { u64 x = rd64(fadt + 208 + 4); if (x && x < 0x10000) g_pmTmr = (u16)x; }
    if (len >= 172 + 12) { u64 x = rd64(fadt + 172 + 4); if (x) g_pm1aCnt = (u16)x; }
    u64 dsdt = 0;
    if (len >= 140 + 8) dsdt = rd64(fadt + 140);
    if (!dsdt) dsdt = rd32(fadt + 40);
    if (dsdt) parseS5(dsdt);
}

void scanSdt(u64 sdtPa, bool xsdt) {
    const u8* sdt = mapTable(sdtPa);
    if (!sdt) return;
    if (!sig4(sdt, xsdt ? "XSDT" : "RSDT")) return;
    u32 len = rd32(sdt + 4);
    u32 n = (len > 36) ? (len - 36) / (xsdt ? 8 : 4) : 0;
    for (u32 i = 0; i < n; ++i) {
        const u8* e = sdt + 36 + i * (xsdt ? 8 : 4);
        u64 pa = xsdt ? rd64(e) : rd32(e);
        const u8* t = mapPhys(pa, 8);
        if (sig4(t, "FACP")) { parseFadt(pa); return; }
    }
}

// Встроенный контроллер (EC) ноутбука: порты 0x62 (данные) и 0x66 (команда/статус).
// Без ECDT и AML берём стандартные порты, их держат почти все ноутбуки x86.
constexpr u16 EC_DATA = 0x62, EC_SC = 0x66;
constexpr u8 EC_OBF = 0x01, EC_IBF = 0x02, EC_SCI_EVT = 0x20, EC_QR = 0x84;
constexpr int EC_WAIT_US = 2000;       // EC отвечает за сотни микросекунд
constexpr int EC_MAX_QUERIES = 8;      // за один опрос, чтобы не застрять на болтливом EC

bool ecWait(u8 mask, bool set) {
    for (int i = 0; i < EC_WAIT_US; ++i) {
        if (((io::inb(EC_SC) & mask) != 0) == set) return true;
        io::inb(0x80);                 // ~1 мкс
    }
    return false;
}

// Событие EC: команда QR_EC, ответ - номер метода _Qxx. Пока событие не забрали,
// EC держит SCI и больше ничего не шлёт (на Dell так приходят кнопки громкости).
int ecQuery() {
    u8 st = io::inb(EC_SC);
    if (st == 0xFF || !(st & EC_SCI_EVT)) return -1;
    if (!ecWait(EC_IBF, false)) return -1;
    io::outb(EC_SC, EC_QR);
    if (!ecWait(EC_OBF, true)) return -1;
    return io::inb(EC_DATA);
}

void queueSci(u16 pm1, u64 gpe, int ec) {
    u64 fl;
    asm volatile("pushfq; pop %0; cli" : "=r"(fl) :: "memory");
    u8 next = (u8)((g_sciHead + 1) % SCI_Q);
    if (next != g_sciTail) {
        g_sciQ[g_sciHead] = { pm1, gpe, ec };
        g_sciHead = next;
    }
    if (fl & (1u << 9)) asm volatile("sti" ::: "memory");
}
}

void* mapAcpi(u64 pa, u64 len) {
    u64 off = pa & 0xFFF, first = pa & ~0xFFFULL;
    u64 pages = (off + len + 0xFFF) / 0x1000;
    for (int i = 0; i < g_nAcpiMaps; ++i)
        if (g_acpiMaps[i].first <= first && first + pages * 0x1000 <= g_acpiMaps[i].first + g_acpiMaps[i].pages * 0x1000)
            return reinterpret_cast<void*>(g_acpiMaps[i].va + (first - g_acpiMaps[i].first) + off);
    u64 base = SCRATCH_BASE + (g_scratchPage << 12);
    for (u64 i = 0; i < pages; ++i) mapPage(base + (i << 12), first + (i << 12), P_PCD | P_PWT);
    g_scratchPage += pages;
    if (g_nAcpiMaps < ACPI_MAPS) g_acpiMaps[g_nAcpiMaps++] = { first, pages, base };
    else { for (int i = 1; i < ACPI_MAPS; ++i) g_acpiMaps[i - 1] = g_acpiMaps[i]; g_acpiMaps[ACPI_MAPS - 1] = { first, pages, base }; }
    return reinterpret_cast<void*>(base + off);
}
u64 rsdpPhys() { return g_rsdpPhys; }
void handOverEvents() { g_handedOver = true; }
void notePowerButton() { g_buttonFlag = true; }
void noteEcEvent(int q) { queueSci(0, 0, q); }

// Раньше тут было прерывание SCI (IRQ 9). Оно по уровню: снять биты GPE мало, EC
// держит линию, пока у него не заберут событие, и ядро 0 крутилось в прерывании
// без конца. На M6400 так "умирал" весь ввод после кнопок громкости: клавиатура,
// тачпад и USB живут на ядре 0, а картинку рисовали остальные. Теперь только опрос.
void pollEvents() {
    // События разбирает uACPI (acpi/acpi.cpp): снимать их тут значит отнять у него.
    if (g_handedOver) return;
    static u64 s_last = 0;
    u64 hz = pit::hz() ? pit::hz() : 100, now = pit::ticks();
    if (now - s_last < hz / 20) return;
    s_last = now;

    for (int k = 0; k < EC_MAX_QUERIES; ++k) {
        int q = ecQuery();
        if (q < 0) break;
        if (q == 0) break;              // "событий нет"
        queueSci(0, 0, q);
        // Каждый номер по разу в журнал: по фото dmesg видно, что шлёт кнопка.
        static u8 s_seen[32] = {};
        if (!(s_seen[q >> 3] & (1u << (q & 7)))) {
            s_seen[q >> 3] |= (u8)(1u << (q & 7));
            klog::f("acpi: событие EC _Q%02X\n", q);
        }
    }

    u16 pm1 = g_pm1aEvt ? io::inw(g_pm1aEvt) : 0;
    // Кнопку питания оставляем buttonPressed(), остальные фиксированные события снимаем.
    u16 clear = (u16)(pm1 & ~PWRBTN_STS & 0x8F31);
    if (clear) io::outw(g_pm1aEvt, clear);
    u64 gpe = 0;
    u8 statusBytes = (u8)(g_gpe0Len / 2);
    if (g_gpe0 && statusBytes) {
        u8 n = statusBytes > 8 ? 8 : statusBytes;
        for (u8 i = 0; i < n; ++i) {
            u8 v = io::inb((u16)(g_gpe0 + i));
            if (v) { gpe |= (u64)v << (i * 8); io::outb((u16)(g_gpe0 + i), v); }
        }
    }
    if (clear || gpe) queueSci(clear, gpe, -1);
}

// Передача событий питания от прошивки системе: команда в SMI_CMD, дальше прошивка сама
// ставит SCI_EN. Делать это надо до того, как мы заберём у неё контроллеры USB: её
// обработчик SMI обходит и их. На UEFI режим обычно уже включён.
void enterAcpiMode() {
    if (!g_smiCmd || !g_acpiEnable || !g_pm1aCnt) return;
    if (io::inw(g_pm1aCnt) & SCI_EN) { g_mode = MODE_ALREADY; return; }
    io::outb(g_smiCmd, g_acpiEnable);
    for (int ms = 0; ms < MODE_WAIT_MS; ++ms) {
        if (io::inw(g_pm1aCnt) & SCI_EN) { g_mode = MODE_ENTERED; return; }
        if (!pmDelayUs(1000)) for (int i = 0; i < 1000; ++i) io::inb(0x80);
    }
    g_mode = MODE_REFUSED;
}

const char* acpiModeText() {
    switch (g_mode) {
        case MODE_ALREADY: return "включён прошивкой";
        case MODE_ENTERED: return "включили до USB";
        case MODE_REFUSED: return "прошивка не ответила";
        default: return "переключать нечем";
    }
}

void init(u64 rsdpAddr) {
    if (!rsdpAddr) return;
    g_rsdpPhys = rsdpAddr >= 0xffff800000000000ULL ? rsdpAddr - pmm::hhdm() : rsdpAddr;

    const u8* rsdp = (rsdpAddr >= 0xffff800000000000ULL)
                       ? reinterpret_cast<const u8*>(rsdpAddr)
                       : mapPhys(rsdpAddr, 64);
    if (!(rsdp[0] == 'R' && rsdp[1] == 'S' && rsdp[2] == 'D' && rsdp[3] == ' ')) return;
    u8 rev = rsdp[15];
    if (rev >= 2) {
        u64 xsdt = rd64(rsdp + 24);
        if (xsdt) scanSdt(xsdt, true);
    }
    u32 rsdt = rd32(rsdp + 16);
    if (rsdt) scanSdt(rsdt, false);
}

void logOff() { klog::f("выключение: PM1a %x, PM1b %x, тип S5 %d%s\n", g_pm1aCnt, g_pm1bCnt, g_slpTypA >> 10, g_acpiReady ? "" : " (в основной таблице ACPI нет)"); }
bool acpiReady() { return g_acpiReady || g_pm1aCnt != 0; }
u16 sciIrq() { return g_sci; }

bool pollSciEvent(SciEvent& out) {
    u64 fl;
    asm volatile("pushfq; pop %0; cli" : "=r"(fl) :: "memory");
    if (g_sciTail == g_sciHead) {
        if (fl & (1u << 9)) asm volatile("sti" ::: "memory");
        return false;
    }
    out = g_sciQ[g_sciTail];
    g_sciTail = (u8)((g_sciTail + 1) % SCI_Q);
    if (fl & (1u << 9)) asm volatile("sti" ::: "memory");
    return true;
}

u16 pmTimerPort() { return g_pmTmr; }
u32 pmTimerBits() { return g_pmBits; }
u32 pmTimerRead() { return g_pmTmr ? io::inl(g_pmTmr) & (g_pmBits == 32 ? 0xFFFFFFFFu : 0xFFFFFFu) : 0; }

bool pmDelayUs(u64 us) {
    if (!g_pmTmr) return false;
    u64 need = us * PM_TIMER_HZ / 1000000, done = 0;
    u32 mask = g_pmBits == 32 ? 0xFFFFFFFFu : 0xFFFFFFu;
    u32 prev = pmTimerRead();
    while (done < need) {
        u32 now = pmTimerRead();
        done += (now - prev) & mask;
        prev = now;
        asm volatile("pause");
    }
    return true;
}

// Без этого ОС кнопку не слышала и выключить можно было только удержанием на пять секунд.
// Статус встаёт и без прерывания SCI, поэтому хватает опроса.
bool buttonPressed() {
    if (g_handedOver) { bool b = g_buttonFlag; g_buttonFlag = false; return b; }
    if (!g_pm1aEvt || !(io::inw(g_pm1aEvt) & PWRBTN_STS)) return false;
    io::outw(g_pm1aEvt, PWRBTN_STS);
    return true;
}

namespace {
constexpr u32 PREPARE_MS = 4000;
constexpr int OFF_TRIES = 3, OFF_WAIT_MS = 700;
constexpr u16 SLP_EN = 1 << 13, SLP_TYP = 7 << 10, PM1_STATUS = 0x8F31;

// Порядок из стандарта ACPI (16.1.6): снять старые события, назвать тип сна, потом дать команду.
// Прочие биты регистра остаются как были: часть плат смотрит и на них.
void enterS5() {
    u64 fl;
    asm volatile("pushfq; pop %0; cli" : "=r"(fl) :: "memory");
    if (g_pm1aEvt) io::outw(g_pm1aEvt, PM1_STATUS);
    const u16 ca = (u16)((io::inw(g_pm1aCnt) & ~(SLP_EN | SLP_TYP)) | g_slpTypA);
    const u16 cb = g_pm1bCnt ? (u16)((io::inw(g_pm1bCnt) & ~(SLP_EN | SLP_TYP)) | g_slpTypB) : (u16)0;
    io::outw(g_pm1aCnt, ca);
    if (g_pm1bCnt) io::outw(g_pm1bCnt, cb);
    asm volatile("wbinvd" ::: "memory");
    io::outw(g_pm1aCnt, (u16)(ca | SLP_EN));
    if (g_pm1bCnt) io::outw(g_pm1bCnt, (u16)(cb | SLP_EN));
    if (fl & (1u << 9)) asm volatile("sti" ::: "memory");
}
}

[[noreturn]] void shutdown() {
    hda::off();                          // иначе карта крутит последний кусок звука, пока компьютер гаснет
    u8 a = 0, b = 0;
    if (acpi::prepareOff(PREPARE_MS, a, b)) { g_slpTypA = (u16)(a << 10); g_slpTypB = (u16)(b << 10); g_acpiReady = g_pm1aCnt != 0; }
    nvme::shutdown();
    for (int i = 0; i < OFF_TRIES; ++i) {
        if (g_acpiReady) enterS5();
        // Эмуляторы без ACPI: старые QEMU, Bochs, VirtualBox.
        io::outw(0x604, 0x2000);
        io::outw(0xB004, 0x2000);
        io::outw(0x600, 0x34);
        for (int ms = 0; ms < OFF_WAIT_MS; ++ms) if (!pmDelayUs(1000)) pit::spinMs(1);
    }
    ui::splash::stayedOn();
    asm volatile("cli");
    for (;;) asm volatile("hlt");
}

[[noreturn]] void reboot() {
    hda::off();
    nvme::shutdown();
    asm volatile("cli");
    u8 st;
    do { st = io::inb(0x64); if (st & 0x01) io::inb(0x60); } while (st & 0x02);
    io::outb(0x64, 0xFE);
    struct { u16 limit; u64 base; } __attribute__((packed)) nullIdt = { 0, 0 };
    asm volatile("lidt %0" : : "m"(nullIdt));
    asm volatile("int3");
    for (;;) asm volatile("hlt");
}
}
