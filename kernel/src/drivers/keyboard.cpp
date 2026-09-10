// ЫвакОС - драйвер клавиатуры PS/2.
// Scancode set 1. Раскладки US и RU (ЙЦУКЕН). Переключение: левый Alt + левый Shift.
#include "keyboard.hpp"
#include "../io.h"
#include "../cpu/interrupts.hpp"
#include "../cpu/pic.hpp"

namespace yvak::keyboard {

using namespace yvak::io;
using yvak::u8;
using yvak::u32;

namespace {

constexpr int N = 0x59;

// --- US раскладка ---
const u32 us_lower[N] = {
/*00*/ 0,0,
/*02*/ '1','2','3','4','5','6','7','8','9','0','-','=',
/*0E*/ 8 /*bksp*/, '\t',
/*10*/ 'q','w','e','r','t','y','u','i','o','p','[',']',
/*1C*/ '\n', 0/*lctrl*/,
/*1E*/ 'a','s','d','f','g','h','j','k','l',';','\'',
/*29*/ '`', 0/*lshift*/, '\\',
/*2C*/ 'z','x','c','v','b','n','m',',','.','/',
/*36*/ 0/*rshift*/, '*', 0/*lalt*/, ' '
};
const u32 us_upper[N] = {
/*00*/ 0,0,
/*02*/ '!','@','#','$','%','^','&','*','(',')','_','+',
/*0E*/ 8, '\t',
/*10*/ 'Q','W','E','R','T','Y','U','I','O','P','{','}',
/*1C*/ '\n', 0,
/*1E*/ 'A','S','D','F','G','H','J','K','L',':','"',
/*29*/ '~', 0, '|',
/*2C*/ 'Z','X','C','V','B','N','M','<','>','?',
/*36*/ 0, '*', 0, ' '
};

// --- RU раскладка (кодовые точки кириллицы) ---
const u32 ru_lower[N] = {
/*00*/ 0,0,
/*02*/ '1','2','3','4','5','6','7','8','9','0','-','=',
/*0E*/ 8, '\t',
/*10*/ 0x439,0x446,0x443,0x43A,0x435,0x43D,0x433,0x448,0x449,0x437,0x445,0x44A,
/*1C*/ '\n', 0,
/*1E*/ 0x444,0x44B,0x432,0x430,0x43F,0x440,0x43E,0x43B,0x434,0x436,0x44D,
/*29*/ 0x451, 0, '\\',
/*2C*/ 0x44F,0x447,0x441,0x43C,0x438,0x442,0x44C,0x431,0x44E,'.',
/*36*/ 0, '*', 0, ' '
};
const u32 ru_upper[N] = {
/*00*/ 0,0,
/*02*/ '!','"',0x2116/*№*/,';','%',':','?','*','(',')','_','+',
/*0E*/ 8, '\t',
/*10*/ 0x419,0x426,0x423,0x41A,0x415,0x41D,0x413,0x428,0x429,0x417,0x425,0x42A,
/*1C*/ '\n', 0,
/*1E*/ 0x424,0x42B,0x412,0x410,0x41F,0x420,0x41E,0x41B,0x414,0x416,0x42D,
/*29*/ 0x401, 0, '/',
/*2C*/ 0x42F,0x427,0x421,0x41C,0x418,0x422,0x42C,0x411,0x42E,',',
/*36*/ 0, '*', 0, ' '
};

// --- Состояние ---
volatile bool g_shift = false, g_ctrl = false, g_alt = false, g_caps = false;
Layout g_layout = Layout::US;
volatile bool g_layoutChanged = false;

// Кольцевой буфер событий.
u32 g_buf[256];
volatile u8 g_head = 0, g_tail = 0;

void push(u32 cp) {
    u8 next = (u8)(g_head + 1);
    if (next == g_tail) return; // переполнение - отбрасываем
    g_buf[g_head] = cp;
    g_head = next;
}

bool isLetter(u32 cp) {
    return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') ||
           (cp >= 0x410 && cp <= 0x44F) || cp == 0x401 || cp == 0x451;
}

void emit(u8 sc) {
    if (sc >= N) return;
    const u32* lower = (g_layout == Layout::RU) ? ru_lower : us_lower;
    const u32* upper = (g_layout == Layout::RU) ? ru_upper : us_upper;
    u32 base = lower[sc];
    if (base == 0) return;
    if (g_ctrl) {                                   // Ctrl+буква -> хоткей (US-раскладка)
        u32 k = 0;
        switch (base) {
            case 'c': k = KEY_CTRL_C; break; case 'x': k = KEY_CTRL_X; break;
            case 'v': k = KEY_CTRL_V; break; case 'z': k = KEY_CTRL_Z; break;
            case 'y': k = KEY_CTRL_Y; break; case 's': k = KEY_CTRL_S; break;
            case 'a': k = KEY_CTRL_A; break;
            case 'n': k = KEY_CTRL_N; break; case 'r': k = KEY_CTRL_R; break;
            // Меню "Пуск" с клавиатуры: мышь есть не всегда, да и просто удобнее.
            case 'e': k = KEY_MENU;    break;
        }
        if (k) push(k);
        return;                                     // прочие Ctrl+клавиши подавляем
    }
    bool shifted = g_shift;
    if (g_caps && isLetter(base)) shifted = !shifted;
    u32 cp = shifted ? upper[sc] : lower[sc];
    if (cp) push(cp);
}

// Общая обработка клавиши по scancode set 1 (для PS/2 и USB).
void processKey(u8 code, bool release, bool extended) {
    if (code == 0x2A || code == 0x36) {            // shift
        g_shift = !release;
        if (!release && g_alt) {
            g_layout = (g_layout == Layout::US) ? Layout::RU : Layout::US;
            g_layoutChanged = true;
        }
        return;
    }
    if (code == 0x1D) { g_ctrl = !release; return; } // ctrl
    if (code == 0x38) {                              // alt
        g_alt = !release;
        if (!release && g_shift) {
            g_layout = (g_layout == Layout::US) ? Layout::RU : Layout::US;
            g_layoutChanged = true;
        }
        return;
    }
    if (code == 0x3A) { if (!release) g_caps = !g_caps; return; } // caps
    if (release) return;
    if (extended) {                                  // стрелки/Home/End/Delete
        u32 k = 0;
        switch (code) {
            case 0x4B: k = KEY_LEFT;   break;
            case 0x4D: k = KEY_RIGHT;  break;
            case 0x48: k = KEY_UP;     break;
            case 0x50: k = KEY_DOWN;   break;
            case 0x47: k = KEY_HOME;   break;
            case 0x4F: k = KEY_END;    break;
            case 0x53: k = KEY_DELETE; break;
            case 0x49: k = KEY_PGUP;   break;
            case 0x51: k = KEY_PGDN;   break;
        }
        if (k) push(k);
        return;
    }
    emit(code);
}

void onIrq(yvak::interrupts::Registers*) {
    u8 sc = inb(0x60);
    static bool extended = false;
    if (sc == 0xE0) { extended = true; return; }
    bool release = sc & 0x80;
    processKey(sc & 0x7F, release, extended);
    extended = false;
}

// --- USB HID: таблица usage -> scancode set 1 ---
u8 g_usb2set1[256] = {0};
void initUsbMap() {
    static const u8 letters[26] = {
        0x1E,0x30,0x2E,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,0x32,
        0x31,0x18,0x19,0x10,0x13,0x1F,0x14,0x16,0x2F,0x11,0x2D,0x15,0x2C };
    for (int i = 0; i < 26; ++i) g_usb2set1[0x04 + i] = letters[i];   // a..z
    static const u8 digits[10] = { 0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B };
    for (int i = 0; i < 10; ++i) g_usb2set1[0x1E + i] = digits[i];    // 1..0
    g_usb2set1[0x28] = 0x1C; // enter
    g_usb2set1[0x29] = 0x01; // esc
    g_usb2set1[0x2A] = 0x0E; // backspace
    g_usb2set1[0x2B] = 0x0F; // tab
    g_usb2set1[0x2C] = 0x39; // space
    g_usb2set1[0x2D] = 0x0C; g_usb2set1[0x2E] = 0x0D; // - =
    g_usb2set1[0x2F] = 0x1A; g_usb2set1[0x30] = 0x1B; // [ ]
    g_usb2set1[0x31] = 0x2B;                          // backslash
    g_usb2set1[0x33] = 0x27; g_usb2set1[0x34] = 0x28; // ; '
    g_usb2set1[0x35] = 0x29;                          // `
    g_usb2set1[0x36] = 0x33; g_usb2set1[0x37] = 0x34; g_usb2set1[0x38] = 0x35; // , . /
    g_usb2set1[0x39] = 0x3A; // caps lock
}

} // namespace

void init() {
    using namespace yvak::interrupts;
    initUsbMap();
    registerHandler(32 + 1, onIrq);   // IRQ1 -> вектор 0x21
    pic::setMask(1, false);           // размаскировать клавиатуру
}

// 8-байтный boot-отчёт USB-клавиатуры: [0]=модификаторы, [2..7]=usage-коды.
void usbReport(const u8* r) {
    static u8 prev[8] = {0};
    static const u8 modBit[6]  = { 0x01, 0x10, 0x02, 0x20, 0x04, 0x40 };
    static const u8 modCode[6] = { 0x1D, 0x1D, 0x2A, 0x36, 0x38, 0x38 };
    for (int m = 0; m < 6; ++m) {
        bool now = r[0] & modBit[m], was = prev[0] & modBit[m];
        if (now && !was) processKey(modCode[m], false, false);
        if (!now && was) processKey(modCode[m], true, false);
    }
    for (int i = 2; i < 8; ++i) {          // отпущенные
        u8 u = prev[i]; if (!u) continue;
        bool still = false;
        for (int j = 2; j < 8; ++j) if (r[j] == u) { still = true; break; }
        if (!still && g_usb2set1[u]) processKey(g_usb2set1[u], true, false);
    }
    // USB HID usage стрелок/Home/End/Delete -> расширенный scancode set 1.
    auto usbArrow = [](u8 u) -> u8 {
        switch (u) {
            case 0x4F: return 0x4D;  // Right
            case 0x50: return 0x4B;  // Left
            case 0x51: return 0x50;  // Down
            case 0x52: return 0x48;  // Up
            case 0x4A: return 0x47;  // Home
            case 0x4D: return 0x4F;  // End
            case 0x4C: return 0x53;  // Delete
            case 0x4B: return 0x49;  // Page Up
            case 0x4E: return 0x51;  // Page Down
        }
        return 0;
    };
    for (int i = 2; i < 8; ++i) {          // нажатые
        u8 u = r[i]; if (!u) continue;
        bool old = false;
        for (int j = 2; j < 8; ++j) if (prev[j] == u) { old = true; break; }
        if (old) continue;
        u8 ext = usbArrow(u);
        if (ext) processKey(ext, false, true);
        else if (g_usb2set1[u]) processKey(g_usb2set1[u], false, false);
    }
    for (int i = 0; i < 8; ++i) prev[i] = r[i];
}

bool poll(u32& cp) {
    if (g_tail == g_head) return false;
    cp = g_buf[g_tail];
    g_tail = (u8)(g_tail + 1);
    return true;
}

Layout layout() { return g_layout; }
void setLayout(Layout l) { if (g_layout != l) { g_layout = l; g_layoutChanged = true; } }

bool consumeLayoutChange() {
    if (!g_layoutChanged) return false;
    g_layoutChanged = false;
    return true;
}

} // namespace yvak::keyboard
