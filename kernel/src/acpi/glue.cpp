// ЫвакОС - то, что uACPI просит у ядра (uacpi/kernel_api.h): память, порты, PCI,
// время, замки, работа в фоне. Прерывание SCI не заводим: на M6400 оно по уровню
// крутилось без конца. Вместо него acpi.cpp зовёт обработчик опросом (pollIrq).
#include "glue.hpp"
#include <uacpi/kernel_api.h>
#include "../io.h"
#include "../power.hpp"
#include "../drivers/pci.hpp"
#include "../mem/heap.hpp"
#include "../cpu/pit.hpp"
#include "../sched/sched.hpp"
#include "../lib/klog.hpp"

using namespace yvak;

namespace {
// ---- Замки без уступки: uACPI держит их коротко и иногда с выключенными прерываниями.
struct Spin { volatile int v = 0; };

u64 irqSave() { u64 f; asm volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
void irqRestore(u64 f) { if (f & (1u << 9)) asm volatile("sti" ::: "memory"); }

void spinLock(Spin* s) {
    for (;;) {
        int one = 1;
        asm volatile("xchg %0, %1" : "+r"(one), "+m"(s->v) :: "memory");
        if (!one) return;
        while (s->v) asm volatile("pause");
    }
}
void spinUnlock(Spin* s) { asm volatile("" ::: "memory"); s->v = 0; }

struct Semaphore { Spin lock; volatile u32 units = 0; };

// ---- Работа в фоне: GPE-методы и Notify. Один поток, очередь по кругу.
struct Work { uacpi_work_handler fn; uacpi_handle ctx; };
constexpr int WORK_Q = 128;
Work g_work[WORK_Q];
volatile int g_workHead = 0, g_workTail = 0, g_workRunning = 0;
Spin g_workLock;
int g_workThread = -1;

[[noreturn]] void workThread() {
    for (;;) {
        Work w{};
        bool have = false;
        u64 f = irqSave(); spinLock(&g_workLock);
        if (g_workTail != g_workHead) {
            w = g_work[g_workTail];
            g_workTail = (g_workTail + 1) % WORK_Q;
            have = true;
            ++g_workRunning;
        }
        spinUnlock(&g_workLock); irqRestore(f);
        if (!have) { sched::nap(5); continue; }
        w.fn(w.ctx);
        __atomic_sub_fetch(&g_workRunning, 1, __ATOMIC_SEQ_CST);
    }
}

// ---- "Прерывания": обработчики, которые acpi.cpp зовёт опросом.
struct Irq { uacpi_interrupt_handler fn; uacpi_handle ctx; bool used; };
constexpr int MAX_IRQ = 4;
Irq g_irq[MAX_IRQ];

u64 msNow() { u32 hz = pit::hz() ? pit::hz() : 100; return pit::ticks() * 1000 / hz; }
}

namespace yvak::acpi::glue {
void start() {
    if (g_workThread >= 0) return;
    g_workThread = sched::create(workThread, 64 * 1024);
    if (g_workThread >= 0) sched::setName(g_workThread, "ACPI (работа)");
}
void pollIrq() {
    for (Irq& i : g_irq) if (i.used) i.fn(i.ctx);
}
}

extern "C" {

uacpi_status uacpi_kernel_get_rsdp(uacpi_phys_addr* out) {
    u64 p = power::rsdpPhys();
    if (!p) return UACPI_STATUS_NOT_FOUND;
    *out = p;
    return UACPI_STATUS_OK;
}

void* uacpi_kernel_map(uacpi_phys_addr addr, uacpi_size len) { return power::mapAcpi(addr, len); }
void uacpi_kernel_unmap(void*, uacpi_size) {}   // окно адресов большое, отображения переиспользуются

void uacpi_kernel_log(uacpi_log_level lvl, const uacpi_char* msg) {
    if (lvl > UACPI_LOG_INFO) return;
    klog::f("uacpi: %s%s", lvl == UACPI_LOG_ERROR ? "ошибка: " : lvl == UACPI_LOG_WARN ? "внимание: " : "", msg);
}

// ---- PCI: только сегмент 0 и первые 256 байт (порты 0xCF8), этого хватает AML.
struct PciDev { u8 bus, slot, func; };

uacpi_status uacpi_kernel_pci_device_open(uacpi_pci_address a, uacpi_handle* out) {
    if (a.segment) return UACPI_STATUS_UNIMPLEMENTED;
    auto* d = static_cast<PciDev*>(heap::kmalloc(sizeof(PciDev)));
    if (!d) return UACPI_STATUS_OUT_OF_MEMORY;
    *d = { a.bus, a.device, a.function };
    *out = d;
    return UACPI_STATUS_OK;
}
void uacpi_kernel_pci_device_close(uacpi_handle h) { heap::kfree(h); }

static uacpi_status pciRead(uacpi_handle h, uacpi_size off, u32 width, u32* v) {
    if (off + width > 256) return UACPI_STATUS_INVALID_ARGUMENT;
    auto* d = static_cast<PciDev*>(h);
    u32 dw = pci::read32(d->bus, d->slot, d->func, (u8)(off & ~3u));
    u32 sh = (u32)(off & 3) * 8;
    *v = width == 4 ? dw : (dw >> sh) & (width == 2 ? 0xFFFFu : 0xFFu);
    return UACPI_STATUS_OK;
}
static uacpi_status pciWrite(uacpi_handle h, uacpi_size off, u32 width, u32 v) {
    if (off + width > 256) return UACPI_STATUS_INVALID_ARGUMENT;
    auto* d = static_cast<PciDev*>(h);
    u8 base = (u8)(off & ~3u);
    if (width == 4) { pci::write32(d->bus, d->slot, d->func, base, v); return UACPI_STATUS_OK; }
    u32 dw = pci::read32(d->bus, d->slot, d->func, base);
    u32 sh = (u32)(off & 3) * 8, mask = (width == 2 ? 0xFFFFu : 0xFFu) << sh;
    pci::write32(d->bus, d->slot, d->func, base, (dw & ~mask) | ((v << sh) & mask));
    return UACPI_STATUS_OK;
}
uacpi_status uacpi_kernel_pci_read8(uacpi_handle h, uacpi_size o, uacpi_u8* v) { u32 x; auto s = pciRead(h, o, 1, &x); *v = (u8)x; return s; }
uacpi_status uacpi_kernel_pci_read16(uacpi_handle h, uacpi_size o, uacpi_u16* v) { u32 x; auto s = pciRead(h, o, 2, &x); *v = (u16)x; return s; }
uacpi_status uacpi_kernel_pci_read32(uacpi_handle h, uacpi_size o, uacpi_u32* v) { return pciRead(h, o, 4, v); }
uacpi_status uacpi_kernel_pci_write8(uacpi_handle h, uacpi_size o, uacpi_u8 v) { return pciWrite(h, o, 1, v); }
uacpi_status uacpi_kernel_pci_write16(uacpi_handle h, uacpi_size o, uacpi_u16 v) { return pciWrite(h, o, 2, v); }
uacpi_status uacpi_kernel_pci_write32(uacpi_handle h, uacpi_size o, uacpi_u32 v) { return pciWrite(h, o, 4, v); }

// ---- Порты: ручка - это просто базовый адрес.
uacpi_status uacpi_kernel_io_map(uacpi_io_addr base, uacpi_size, uacpi_handle* out) {
    *out = reinterpret_cast<uacpi_handle>((usize)base);
    return UACPI_STATUS_OK;
}
void uacpi_kernel_io_unmap(uacpi_handle) {}
static u16 port(uacpi_handle h, uacpi_size o) { return (u16)((usize)h + o); }
uacpi_status uacpi_kernel_io_read8(uacpi_handle h, uacpi_size o, uacpi_u8* v) { *v = io::inb(port(h, o)); return UACPI_STATUS_OK; }
uacpi_status uacpi_kernel_io_read16(uacpi_handle h, uacpi_size o, uacpi_u16* v) { *v = io::inw(port(h, o)); return UACPI_STATUS_OK; }
uacpi_status uacpi_kernel_io_read32(uacpi_handle h, uacpi_size o, uacpi_u32* v) { *v = io::inl(port(h, o)); return UACPI_STATUS_OK; }
uacpi_status uacpi_kernel_io_write8(uacpi_handle h, uacpi_size o, uacpi_u8 v) { io::outb(port(h, o), v); return UACPI_STATUS_OK; }
uacpi_status uacpi_kernel_io_write16(uacpi_handle h, uacpi_size o, uacpi_u16 v) { io::outw(port(h, o), v); return UACPI_STATUS_OK; }
uacpi_status uacpi_kernel_io_write32(uacpi_handle h, uacpi_size o, uacpi_u32 v) { io::outl(port(h, o), v); return UACPI_STATUS_OK; }

void* uacpi_kernel_alloc(uacpi_size size) { return heap::kmalloc(size ? size : 1); }
void uacpi_kernel_free(void* mem, uacpi_size) { if (mem) heap::kfree(mem); }

uacpi_u64 uacpi_kernel_get_nanoseconds_since_boot(void) { return msNow() * 1000000ull; }

void uacpi_kernel_stall(uacpi_u8 usec) {
    if (power::pmDelayUs(usec)) return;
    for (u32 i = 0; i < usec; ++i) io::inb(0x80);   // порт 0x80 читается около микросекунды
}
void uacpi_kernel_sleep(uacpi_u64 msec) { sched::nap((u32)(msec ? msec : 1)); }

uacpi_handle uacpi_kernel_create_semaphore(uacpi_u32 initial) {
    auto* s = static_cast<Semaphore*>(heap::kmalloc(sizeof(Semaphore)));
    if (!s) return nullptr;
    s->lock.v = 0;
    s->units = initial;
    return s;
}
void uacpi_kernel_free_semaphore(uacpi_handle h) { heap::kfree(h); }

uacpi_status uacpi_kernel_wait_for_semaphore(uacpi_handle h, uacpi_u16 timeoutMs) {
    auto* s = static_cast<Semaphore*>(h);
    u64 until = msNow() + timeoutMs;
    for (;;) {
        u64 f = irqSave(); spinLock(&s->lock);
        bool got = s->units > 0;
        if (got) --s->units;
        spinUnlock(&s->lock); irqRestore(f);
        if (got) return UACPI_STATUS_OK;
        if (timeoutMs != 0xFFFF && msNow() >= until) return UACPI_STATUS_TIMEOUT;
        sched::nap(1);
    }
}
void uacpi_kernel_signal_semaphore(uacpi_handle h) {
    auto* s = static_cast<Semaphore*>(h);
    u64 f = irqSave(); spinLock(&s->lock);
    ++s->units;
    spinUnlock(&s->lock); irqRestore(f);
}

// Номер потока +1: ноль и -1 у uACPI значат "никто".
uacpi_thread_id uacpi_kernel_get_thread_id(void) { return reinterpret_cast<uacpi_thread_id>((usize)(sched::current() + 1)); }

uacpi_interrupt_state uacpi_kernel_disable_interrupts(void) { return irqSave(); }
void uacpi_kernel_restore_interrupts(uacpi_interrupt_state s) { irqRestore(s); }

uacpi_status uacpi_kernel_handle_firmware_request(uacpi_firmware_request* r) {
    if (r->type == UACPI_FIRMWARE_REQUEST_TYPE_FATAL)
        klog::f("uacpi: прошивка сообщила о сбое (Fatal), код %x\n", (unsigned)r->fatal.code);
    return UACPI_STATUS_OK;
}

uacpi_status uacpi_kernel_install_interrupt_handler(uacpi_u32 irq, uacpi_interrupt_handler fn, uacpi_handle ctx, uacpi_handle* out) {
    for (int i = 0; i < MAX_IRQ; ++i) {
        if (g_irq[i].used) continue;
        g_irq[i] = { fn, ctx, true };
        *out = &g_irq[i];
        klog::f("acpi: SCI (линия %u) разбираю опросом\n", (unsigned)irq);
        return UACPI_STATUS_OK;
    }
    return UACPI_STATUS_OUT_OF_MEMORY;
}
uacpi_status uacpi_kernel_uninstall_interrupt_handler(uacpi_interrupt_handler, uacpi_handle h) {
    static_cast<Irq*>(h)->used = false;
    return UACPI_STATUS_OK;
}

uacpi_handle uacpi_kernel_create_spinlock(void) {
    auto* s = static_cast<Spin*>(heap::kmalloc(sizeof(Spin)));
    if (s) s->v = 0;
    return s;
}
void uacpi_kernel_free_spinlock(uacpi_handle h) { heap::kfree(h); }
uacpi_cpu_flags uacpi_kernel_lock_spinlock(uacpi_handle h) { u64 f = irqSave(); spinLock(static_cast<Spin*>(h)); return f; }
void uacpi_kernel_unlock_spinlock(uacpi_handle h, uacpi_cpu_flags f) { spinUnlock(static_cast<Spin*>(h)); irqRestore(f); }

// Работа: ручка не нужна, всё лежит в очереди.
uacpi_handle uacpi_kernel_create_work_item(void) { return reinterpret_cast<uacpi_handle>(1); }
void uacpi_kernel_free_work_item(uacpi_handle) {}

void uacpi_kernel_schedule_work(uacpi_work_type, uacpi_handle, uacpi_work_handler fn, uacpi_handle ctx) {
    u64 f = irqSave(); spinLock(&g_workLock);
    int next = (g_workHead + 1) % WORK_Q;
    if (next != g_workTail) { g_work[g_workHead] = { fn, ctx }; g_workHead = next; }
    spinUnlock(&g_workLock); irqRestore(f);
}

uacpi_status uacpi_kernel_wait_for_work_completion(void) {
    while (g_workHead != g_workTail || g_workRunning) sched::nap(1);
    return UACPI_STATUS_OK;
}
}
