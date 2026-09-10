// ЫвакОС - IDT и диспетчер прерываний.
#include "interrupts.hpp"
#include "pic.hpp"
#include "pit.hpp"
#include "../sched/sched.hpp"
#include "../syscall.hpp"
#include "../apps/process.hpp"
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
    g_idt[vec].selector    = 0x08;          // код ядра
    g_idt[vec].ist         = 0;
    g_idt[vec].type_attr   = 0x8E;          // present, ring0, interrupt gate
    g_idt[vec].offset_mid  = (addr >> 16) & 0xFFFF;
    g_idt[vec].offset_high = (addr >> 32) & 0xFFFFFFFF;
    g_idt[vec].zero        = 0;
}

const char* kExceptionNames[32] = {
    "Деление на ноль", "Отладка", "NMI", "Точка останова",
    "Переполнение", "Выход за границы", "Неверный опкод", "Нет устройства",
    "Двойная ошибка", "Переполнение копроцессора", "Неверный TSS",
    "Сегмент отсутствует", "Ошибка стека", "Общая защита (#GP)",
    "Ошибка страницы (#PF)", "(резерв)", "Ошибка x87", "Выравнивание",
    "Machine Check", "SIMD", "Виртуализация", "Control Protection",
    "(резерв)", "(резерв)", "(резерв)", "(резерв)", "(резерв)", "(резерв)",
    "Hypervisor", "VMM", "Security", "(резерв)"
};

[[noreturn]] void panic(Registers* r) {
    // Полноэкранная паника: переназначаем консоль на весь framebuffer.
    // Отсечение обязательно сбросить: упасть могли посреди отрисовки окна, и
    // тогда паника нарисовалась бы внутри его рамки. Искал это полдня.
    fb::resetClip();
    const auto& f = fb::get();
    console::init(20, 20, f.width - 40, f.height - 40, 0xFFFFFF, 0x7A1010);
    console::clear();
    console::println("");
    console::println("  ЫвакОС - критическая ошибка ядра (паника)");
    console::print  ("  Исключение #");
    console::printDec(r->vector);
    console::print  (": ");
    console::println(r->vector < 32 ? kExceptionNames[r->vector] : "(неизвестно)");
    console::print  ("  Код ошибки: "); console::printHex(r->error_code); console::println("");
    console::print  ("  RIP: "); console::printHex(r->rip); console::println("");
    console::print  ("  RSP: "); console::printHex(r->rsp); console::println("");
    console::println("");
    console::println("  Система остановлена.");
    fb::present();                       // вытолкнуть на экран (рисовали в back-буфер)

    // Звук ошибки - тот же, что и в системе, и на выставленной громкости.
    // Раньше тут играла мелодия на пищалке: она идёт мимо микшера, мимо
    // громкости и мимо "без звука", и на нормальных колонках это оглушает.
    // Поэтому теперь - обычный звук через звуковую карту, а пищалка остаётся
    // только на случай, когда карты нет вовсе.
    if (audio::muted() || audio::volume() == 0) {
        // Человек попросил тишины - паника не повод её нарушать.
    } else if (yvak::hda::ready()) {
        audio::play(audio::SND_ERROR);
        u32 ms = audio::lengthMs(audio::SND_ERROR);
        if (ms == 0 || ms > 4000) ms = 1200;
        // Прерываний уже нет, поэтому кольцо доливаем сами и время меряем циклом.
        for (u32 t = 0; t < ms; ++t) {
            yvak::hda::pump();
            for (u32 i = 0; i < 1000; ++i) io::wait();      // ~1 мс
        }
    } else {
        speaker::tone(220);                                 // один короткий низкий сигнал
        for (u32 i = 0; i < 300 * 1000; ++i) io::wait();
        speaker::silence();
    }
    for (;;) asm volatile("cli; hlt");
}

} // namespace

extern "C" void* isr_dispatch(Registers* r) {
    void* ret = r;   // по умолчанию продолжаем на том же стеке
    if (r->vector < 32) {
        // Сбой в программе кольца 3 (CPL=3) не должен ронять всё ядро: снимаем
        // только эту программу, ядро и остальные окна живут дальше. В панику
        // уходим лишь при сбое в самом ядре (CPL=0). Это и есть смысл изоляции:
        // кривое приложение калечит себя, а не систему.
        if ((r->cs & 3) == 3 && (r->vector == 6 || r->vector == 13 || r->vector == 14)) {
            process::onFault(r);               // r перенастроен на возврат в поток-исполнитель
        } else {
            panic(r);
        }
    } else if (r->vector == 0x80) {            // системный вызов из кольца 3
        syscall::handle(r);
    } else if (r->vector < 48) {
        u8 irq = static_cast<u8>(r->vector - 32);
        if (r->vector == 32) {                 // IRQ0 - системный таймер
            pit::tick();
            ret = sched::onTimer(r);           // возможное переключение потока
        } else if (g_handlers[r->vector]) {
            g_handlers[r->vector](r);
        }
        pic::eoi(irq);
    }
    return ret;   // прочие вектора игнорируем
}

void init() {
    for (int i = 0; i < 256; ++i) setGate(i, isr_stub_table[i]);
    g_idt[0x80].type_attr = 0xEE;   // системный вызов: present, DPL=3, interrupt gate
    g_idtr.limit = sizeof(g_idt) - 1;
    g_idtr.base = reinterpret_cast<u64>(&g_idt);
    idt_load(&g_idtr);
}

void registerHandler(u8 vector, Handler h) { g_handlers[vector] = h; }
void enable()  { asm volatile("sti"); }
void disable() { asm volatile("cli"); }

} // namespace yvak::interrupts
