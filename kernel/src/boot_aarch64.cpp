// ЫвакОС - точка входа ядра для AArch64 (Raspberry Pi 4 / Cortex-A72).
// Загрузчик: UEFI + Limine (BOOTAA64.EFI), тот же протокол Limine, что и на x86.
//
// Milestone 1: загрузка, framebuffer, шрифт PSF2+кириллица, двойная буферизация,
// рисуем рабочий стол + текст. Подсистемы железа (GIC/таймер/MMU-ring0→EL0/USB)
// подключаются следующими шагами - см. порт-роадмап.

#include "limine.h"
#include "framebuffer.hpp"
#include "font.hpp"
#include "console.hpp"
#include "mem/pmm.hpp"
#include "mem/heap.hpp"

// ---- Запросы к загрузчику Limine (в секции .limine_requests) ----

// Limine 12.x на aarch64 требует base revision >= 6 (на x86 ещё годится 3).
__attribute__((used, section(".limine_requests")))
static volatile LIMINE_BASE_REVISION(6);

__attribute__((used, section(".limine_requests")))
static volatile limine_framebuffer_request framebuffer_request = {
    .id = LIMINE_FRAMEBUFFER_REQUEST, .revision = 0, .response = nullptr,
};

__attribute__((used, section(".limine_requests")))
static volatile limine_hhdm_request hhdm_request = {
    .id = LIMINE_HHDM_REQUEST, .revision = 0, .response = nullptr,
};

__attribute__((used, section(".limine_requests")))
static volatile limine_memmap_request memmap_request = {
    .id = LIMINE_MEMMAP_REQUEST, .revision = 0, .response = nullptr,
};

__attribute__((used, section(".limine_requests_start_marker")))
static volatile LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests_end_marker")))
static volatile LIMINE_REQUESTS_END_MARKER;

namespace {
// На AArch64 нет hlt/cli - гасим прерывания (DAIF) и зацикливаемся на wfi.
[[noreturn]] void hcf() {
    asm volatile("msr daifset, #0xf");
    for (;;) asm volatile("wfi");
}
} // namespace

extern "C" [[noreturn]] void kmain() {
    using namespace yvak;

    if (!LIMINE_BASE_REVISION_SUPPORTED) hcf();

    if (framebuffer_request.response == nullptr ||
        framebuffer_request.response->framebuffer_count < 1 ||
        hhdm_request.response == nullptr ||
        memmap_request.response == nullptr) {
        hcf();
    }

    limine_framebuffer* lfb = framebuffer_request.response->framebuffers[0];
    if (!fb::init(lfb)) hcf();
    if (!font::init()) hcf();

    // Память + двойная буферизация (back-буфер в ОЗУ, масштаб UI).
    pmm::init(hhdm_request.response->offset, memmap_request.response);
    heap::init();
    fb::enableDoubleBuffer();

    const auto& f = fb::get();
    const u32 C_DESKTOP = fb::packHex(0xE7E0D0);   // кремовый
    const u32 C_PANEL   = fb::packHex(0x29384F);   // синий
    const u32 C_ACCENT  = fb::packHex(0xBE3A2B);   // красный

    fb::clear(C_DESKTOP);
    fb::fillRect(0, 0, f.width, 22, C_PANEL);                 // верхняя панель
    fb::fillRect(0, f.height - 6, f.width, 6, C_ACCENT);      // акцентная полоса снизу

    // Заголовок в панели.
    console::init(8, 3, f.width - 16, 18, 0xE7E0D0, 0x29384F);
    console::print("★ ЫвакОС - AArch64 / Raspberry Pi 4 ★");

    // Сообщение в теле рабочего стола.
    console::init(40, 60, f.width - 80, f.height - 120, 0x29384F, 0xE7E0D0);
    console::println("ЫвакОС загрузилась на ARM (AArch64).");
    console::println("");
    console::print("Разрешение: ");
    console::printDec(f.width); console::print(" x "); console::printDec(f.height);
    console::print(" @ "); console::printDec(f.bpp); console::println(" бит");
    console::print("Память: ");
    console::printDec(pmm::totalBytes() / (1024 * 1024)); console::println(" МиБ");
    console::println("");
    console::println("Milestone 1: загрузка + графика + шрифт.");
    console::println("Дальше: GIC, таймер, EL0, USB-ввод.");

    fb::markDirtyAll();
    fb::present();

    hcf();
}
