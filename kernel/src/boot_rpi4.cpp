// ЫвакОС - bare-metal ядро для Raspberry Pi 4 (AArch64), без UEFI/Limine.
// Framebuffer получаем через mailbox-интерфейс VideoCore (свойства, канал 8).
//
// Milestone 1 (bare-metal): загрузка с SD, framebuffer от GPU, шрифт PSF2+кириллица,
// рисуем рабочий стол + текст, затем wfi. MMU выключен (FB пишется напрямую, без кэша) -
// для статичного экрана достаточно; pmm/двойная буферизация/прерывания - дальше.

#include "types.h"
#include "framebuffer.hpp"
#include "font.hpp"
#include "console.hpp"

namespace yvak {

// ---- MMIO Raspberry Pi 4 (low-peripheral режим) ----
static constexpr u64 PERIPH_BASE = 0xFE000000ull;
static constexpr u64 MBOX_BASE   = PERIPH_BASE + 0xB880;

static volatile u32* const MBOX_READ   = reinterpret_cast<volatile u32*>(MBOX_BASE + 0x00);
static volatile u32* const MBOX_STATUS = reinterpret_cast<volatile u32*>(MBOX_BASE + 0x18);
static volatile u32* const MBOX_WRITE  = reinterpret_cast<volatile u32*>(MBOX_BASE + 0x20);

static constexpr u32 MBOX_FULL  = 0x80000000;
static constexpr u32 MBOX_EMPTY = 0x40000000;
static constexpr u32 MBOX_CH_PROP = 8;          // канал свойств (ARM -> VC)
static constexpr u32 MBOX_RESP_OK = 0x80000000;

// Буфер свойств - 16-байтовое выравнивание (требование mailbox).
alignas(16) static volatile u32 g_mbox[36];

static bool mboxCall(u32 channel) {
    // Адрес 16-байт выровнен; младшие 4 бита = номер канала. Мы в нижних 32 бит (0x80000).
    u32 addr = (static_cast<u32>(reinterpret_cast<u64>(&g_mbox[0])) & ~0xFu) | (channel & 0xF);
    while (*MBOX_STATUS & MBOX_FULL) { asm volatile("nop"); }
    *MBOX_WRITE = addr;
    for (;;) {
        while (*MBOX_STATUS & MBOX_EMPTY) { asm volatile("nop"); }
        if (*MBOX_READ == addr) break;
    }
    return g_mbox[1] == MBOX_RESP_OK;
}

// Запросить у GPU линейный framebuffer width×height×32. Возвращает false при отказе.
static bool mailboxFramebuffer(u32 width, u32 height,
                               u8*& base, u64& pitch, u64& outW, u64& outH) {
    volatile u32* m = g_mbox;
    u32 i = 0;
    m[i++] = 0;                  // [0] общий размер (заполним в конце)
    m[i++] = 0;                  // [1] код запроса
    // set physical w/h
    m[i++] = 0x48003; m[i++] = 8; m[i++] = 8; m[i++] = width; m[i++] = height;
    // set virtual w/h
    m[i++] = 0x48004; m[i++] = 8; m[i++] = 8; m[i++] = width; m[i++] = height;
    // set virtual offset (0,0)
    m[i++] = 0x48009; m[i++] = 8; m[i++] = 8; m[i++] = 0; m[i++] = 0;
    // set depth = 32
    m[i++] = 0x48005; m[i++] = 4; m[i++] = 4; m[i++] = 32;
    // set pixel order: 0 = BGR (даёт 0x00RRGGBB в u32 -> сдвиги R16 G8 B0)
    m[i++] = 0x48006; m[i++] = 4; m[i++] = 4; m[i++] = 0;
    // allocate framebuffer (align 4096) -> вернёт [base][size]
    u32 fbIdx = i;
    m[i++] = 0x40001; m[i++] = 8; m[i++] = 8; m[i++] = 4096; m[i++] = 0;
    // get pitch -> вернёт байт на строку
    u32 pitchIdx = i;
    m[i++] = 0x40008; m[i++] = 4; m[i++] = 4; m[i++] = 0;
    m[i++] = 0;                  // end tag
    m[0] = i * 4;                // общий размер в байтах

    if (!mboxCall(MBOX_CH_PROP)) return false;
    u32 fbAddr = m[fbIdx + 3];
    if (!fbAddr) return false;
    base  = reinterpret_cast<u8*>(static_cast<u64>(fbAddr & 0x3FFFFFFF)); // GPU-шина -> физ
    pitch = m[pitchIdx + 3];
    outW  = width;
    outH  = height;
    return true;
}

[[noreturn]] static void halt() { for (;;) asm volatile("wfe"); }

} // namespace yvak

extern "C" [[noreturn]] void kmain() {
    using namespace yvak;

    u8* fbBase = nullptr;
    u64 pitch = 0, w = 0, h = 0;
    if (!mailboxFramebuffer(1920, 1080, fbBase, pitch, w, h)) halt();
    if (!fb::initRaw(fbBase, w, h, pitch, 32, 16, 8, 0)) halt();
    if (!font::init()) halt();

    const auto& f = fb::get();
    const u32 C_DESKTOP = fb::packHex(0xE7E0D0);   // кремовый
    const u32 C_PANEL   = fb::packHex(0x29384F);   // синий
    const u32 C_ACCENT  = fb::packHex(0xBE3A2B);   // красный

    fb::clear(C_DESKTOP);
    fb::fillRect(0, 0, f.width, 28, C_PANEL);
    fb::fillRect(0, f.height - 8, f.width, 8, C_ACCENT);

    console::init(10, 5, f.width - 20, 22, 0xE7E0D0, 0x29384F);
    console::print("★ ЫвакОС - Raspberry Pi 4 (bare-metal AArch64) ★");

    console::init(48, 70, f.width - 96, f.height - 150, 0x29384F, 0xE7E0D0);
    console::println("ЫвакОС загрузилась НА ЖЕЛЕЗЕ - Raspberry Pi 4.");
    console::println("");
    console::print("Разрешение: ");
    console::printDec(f.width); console::print(" x "); console::printDec(f.height);
    console::println(" x 32");
    console::print("Pitch: "); console::printDec(pitch); console::println(" байт/строка");
    console::println("");
    console::println("bare-metal: VideoCore mailbox framebuffer, EL1, MMU off.");
    console::println("Дальше: GIC, таймер, USB-ввод.");

    halt();
}
