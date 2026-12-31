// ЫвакОС - IDT и диспетчер прерываний.
#include "smp.hpp"
#include "../ui/panicscreen.hpp"
#include "../ui/appguard.hpp"
#include "interrupts.hpp"
#include "../lib/klog.hpp"
#include "../sched/sched.hpp"
#include "pic.hpp"
#include "pit.hpp"
#include "../sched/sched.hpp"
#include "../syscall.hpp"
#include "../apps/process.hpp"
#include "../lx/lx.hpp"
#include "../console.hpp"
#include "../framebuffer.hpp"
#include "../drivers/speaker.hpp"
#include "../drivers/hda.hpp"
#include "../audio/audio.hpp"
#include "../io.h"

extern "C" void* isr_stub_table[256];
extern "C" void idt_load(void* idtr);

namespace yvak::interrupts {
namespace {
struct [[gnu::packed]] Gate {
    u16 offset_low;
    u16 selector;
    u8  ist;
    u8  type_attr;
    u16 offset_mid;
    u32 offset_high;
    u32 zero;
};

struct [[gnu::packed]] Idtr {
    u16 limit;
    u64 base;
};

Gate    g_idt[256];
Idtr    g_idtr;
Handler g_handlers[256] = {nullptr};

void setGate(int vec, void* isr) {
    u64 addr = reinterpret_cast<u64>(isr);
    g_idt[vec].offset_low  = addr & 0xFFFF;
    g_idt[vec].selector    = 0x08;
    g_idt[vec].ist         = 0;
    g_idt[vec].type_attr   = 0x8E;
    g_idt[vec].offset_mid  = (addr >> 16) & 0xFFFF;
    g_idt[vec].offset_high = (addr >> 32) & 0xFFFFFFFF;
    g_idt[vec].zero        = 0;
}

const char* kExceptionNames[32] = {
    "Деление на ноль", "Отладка", "NMI", "Точка останова",
    "Переполнение", "Выход за границы (Российской Федерации)", "Неверный опкод", "Нет устройства",
    "Двойная ошибка", "Переполнение копроцессора", "Неверный TSS",
    "Сегмент отсутствует", "Ошибка стека", "Общая защита (#GP)",
    "Ошибка страницы (#PF)", "(резерв)", "Ошибка x87", "Выравнивание",
    "Machine Check", "SIMD", "Виртуализация", "Control Protection",
    "(резерв)", "(резерв)", "(резерв)", "(резерв)", "(резерв)", "(резерв)",
    "Hypervisor", "VMM", "Security", "(резерв)"
};

const char* g_panicReason = nullptr;

[[noreturn]] void panic(Registers* r) {
    smp::haltOthers();
    pit::setHook(nullptr);  // шестерня заставки не должна рисовать поверх экрана ошибки
    fb::resetClip();
    u64 cr2 = 0;
    asm volatile("mov %%cr2, %0" : "=r"(cr2));
    // Вторая ошибка во время рисования приведёт сюда же, и тогда хватит простого текста.
    // С порванным стеком красивый экран даже не пробуем: шрифтам нужна глубина.
    static bool painting = false;
    bool pretty = false;
    if (!painting && sched::stackOk()) {
        painting = true;
        ui::panicscreen::Info info{};
        info.reason = g_panicReason ? g_panicReason : (r->vector < 32 ? kExceptionNames[r->vector] : "неизвестная ошибка");
        info.thread = sched::currentName();
        info.rip = r->rip;
        info.address = cr2;
        info.errorCode = r->error_code;
        info.hasAddress = r->vector == 14;
        info.log = klog::text();
        pretty = ui::panicscreen::paint(info);
    }
    if (!pretty) {
    const auto& f = fb::get();
    console::init(20, 20, f.width - 40, f.height - 40, 0xFFFFFF, 0x7A1010);
    console::clear();
    console::println("");
    console::println("  ОПАНА!! ЫвакОС - критическая ошибка ядра (паника)!");
    if (g_panicReason) {
        console::print("  Причина: "); console::println(g_panicReason);
    } else {
        console::print  ("  Исключение #");
        console::printDec(r->vector);
        console::print  (": ");
        console::println(r->vector < 32 ? kExceptionNames[r->vector] : "(неизвестно)");
    }
    console::print  ("  Поток: "); console::println(sched::currentName());
    if (!sched::stackOk()) console::println("  Стек этого потока переполнен - скорее всего, причина в этом.");
    console::print  ("  Код ошибки: "); console::printHex(r->error_code); console::println("");
    console::print  ("  RIP: "); console::printHex(r->rip); console::println("");
    console::print  ("  RSP: "); console::printHex(r->rsp); console::println("");
    console::println("");

    {
        const char* t = klog::text();
        const char* e = t; while (*e) ++e;
        const char* p = e; int lines = 0;
        while (p > t && lines < 14) { --p; if (*p == '\n') ++lines; }
        if (p > t) ++p;
        console::println("  Последние записи журнала:");
        char line[160];
        while (*p) {
            int k = 0; line[k++] = ' '; line[k++] = ' ';
            while (*p && *p != '\n' && k < 150) line[k++] = *p++;
            while (*p && *p != '\n') ++p;
            if (*p == '\n') ++p;
            line[k] = 0;
            console::println(line);
        }
    }
    console::println("");
    console::println("  Система остановлена, досвидос.");
    fb::present();
    }

    if (audio::muted() || audio::volume() == 0) {
    } else if (yvak::hda::ready()) {
        audio::play(audio::SND_ERROR);
        u32 ms = audio::lengthMs(audio::SND_ERROR);
        if (ms == 0 || ms > 4000) ms = 1200;

        for (u32 t = 0; t < ms; ++t) {
            yvak::hda::pump();
            for (u32 i = 0; i < 1000; ++i) io::wait();
        }
    } else {
        speaker::tone(220);
        for (u32 i = 0; i < 300 * 1000; ++i) io::wait();
        speaker::silence();
    }
    for (;;) asm volatile("cli; hlt");
}
}

[[noreturn]] void panicReason(Registers* r, const char* reason) {
    pit::setHook(nullptr);
    asm volatile("cli");
    g_panicReason = reason;
    panic(r);
}

extern "C" void* isr_dispatch(Registers* r) {
    void* ret = r;
    if (r->vector < 32) {
        if ((r->cs & 3) == 3 && lx::fault(r)) {
            // программа Linux: страницу завели или программу остановили
        } else if ((r->cs & 3) == 3 && r->vector != 2 && r->vector != 18) {
            // Любое исключение программы кольца 3 (деление на ноль, неверная команда,
            // чужая память) снимает только её. NMI и machine check - не её вина.
            process::onFault(r);
        } else if (lx::kernelFault(r)) {
            // ядро упало, работая за программу Linux: снята только она
        } else if (ui::appguard::tryRecover(r)) {
            // упала программа стола: поток интерфейса вернётся в главный цикл, окно закроется
        } else {
            panic(r);
        }
    } else if (r->vector == 0x80) {
        syscall::handle(r);
    } else if (r->vector == 0x82) {
        lx::syscall(r);
    } else if (r->vector == 0x81) {
        ret = sched::onYield(r);
    } else if (r->vector == smp::TIMER_VECTOR) {
        smp::eoi();
        lx::tick(r);
        process::onTick(r);
        ret = sched::onTimer(r);
    } else if (r->vector == smp::BSP_TICK_VECTOR) {
        // Тик первого ядра без 8254 (панель Мостех): без lx::tick часы программ Linux стоят
        // на нуле, и WebKit останавливает себя.
        smp::eoi();
        lx::tick(r);
        process::onTick(r);
        pit::tick();
        ret = sched::onTimer(r);
    } else if (r->vector == smp::TLB_VECTOR) {
        smp::eoi();
        smp::onTlbIpi();
    } else if (r->vector == smp::KICK_VECTOR) {
        smp::eoi();
        ret = sched::onYield(r);
    } else if (r->vector == smp::HALT_VECTOR) {
        for (;;) asm volatile("cli; hlt");
    } else if (r->vector == smp::SPURIOUS_VECTOR) {
    } else if (r->vector < 48) {
        u8 irq = static_cast<u8>(r->vector - 32);
        if (r->vector == 32) {
            lx::tick(r);
            process::onTick(r);
            pit::tick();
            ret = sched::onTimer(r);
        } else if (g_handlers[r->vector]) {
            g_handlers[r->vector](r);
        }
        pic::eoi(irq);
    }
    return ret;
}

void init() {
    for (int i = 0; i < 256; ++i) setGate(i, isr_stub_table[i]);
    g_idt[0x80].type_attr = 0xEE;
    g_idtr.limit = sizeof(g_idt) - 1;
    g_idtr.base = reinterpret_cast<u64>(&g_idt);
    idt_load(&g_idtr);
}

void reloadIdt() { idt_load(&g_idtr); }

void registerHandler(u8 vector, Handler h) { g_handlers[vector] = h; }
void enable()  { asm volatile("sti"); }
void disable() { asm volatile("cli"); }
}

extern "C" void idt_reload() { yvak::interrupts::reloadIdt(); }
