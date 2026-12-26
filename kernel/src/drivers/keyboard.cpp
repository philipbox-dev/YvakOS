// ЫвакОС - драйвер клавиатуры PS/2.

#include "keyboard.hpp"
#include "../lib/klog.hpp"
#include "ps2.hpp"
#include "../io.h"
#include "../cpu/interrupts.hpp"
#include "../cpu/pic.hpp"
#include "../cpu/pit.hpp"

namespace yvak::keyboard {
using namespace yvak::io;
using yvak::u8;
using yvak::u32;

namespace {
constexpr int N = 0x59;

const u32 us_lower[N] = {
 0,0,
 '1','2','3','4','5','6','7','8','9','0','-','=',
 8 , '\t',
 'q','w','e','r','t','y','u','i','o','p','[',']',
 '\n', 0 ,
 'a','s','d','f','g','h','j','k','l',';','\'',
 '`', 0 , '\\',
 'z','x','c','v','b','n','m',',','.','/',
 0 , '*', 0 , ' '
};
const u32 us_upper[N] = {
 0,0,
 '!','@','#','$','%','^','&','*','(',')','_','+',
 8, '\t',
 'Q','W','E','R','T','Y','U','I','O','P','{','}',
 '\n', 0,
 'A','S','D','F','G','H','J','K','L',':','"',
 '~', 0, '|',
 'Z','X','C','V','B','N','M','<','>','?',
 0, '*', 0, ' '
};

const u32 ru_lower[N] = {
 0,0,
 '1','2','3','4','5','6','7','8','9','0','-','=',
 8, '\t',
 0x439,0x446,0x443,0x43A,0x435,0x43D,0x433,0x448,0x449,0x437,0x445,0x44A,
 '\n', 0,
 0x444,0x44B,0x432,0x430,0x43F,0x440,0x43E,0x43B,0x434,0x436,0x44D,
 0x451, 0, '\\',
 0x44F,0x447,0x441,0x43C,0x438,0x442,0x44C,0x431,0x44E,'.',
 0, '*', 0, ' '
};
const u32 ru_upper[N] = {
 0,0,
 '!','"',0x2116 ,';','%',':','?','*','(',')','_','+',
 8, '\t',
 0x419,0x426,0x423,0x41A,0x415,0x41D,0x413,0x428,0x429,0x417,0x425,0x42A,
 '\n', 0,
 0x424,0x42B,0x412,0x410,0x41F,0x420,0x41E,0x41B,0x414,0x416,0x42D,
 0x401, 0, '/',
 0x42F,0x427,0x421,0x41C,0x418,0x422,0x42C,0x411,0x42E,',',
 0, '*', 0, ' '
};

volatile bool g_lshift = false, g_rshift = false, g_ctrl = false, g_alt = false, g_super = false, g_caps = false;
Layout g_layout = Layout::US;
volatile bool g_layoutChanged = false;
// Незнакомые коды E0: 1 - пришёл, ждёт записи в журнал (из прерывания журнал не трогаем), 2 - записан.
volatile u8 g_unknownSeen[128] = {};

bool g_comboArmed = false;

Event g_q[256];
volatile u8 g_head = 0, g_tail = 0;
// 256 мест: индексы u8 заворачиваются сами. Было 128, и после 128 нажатий очередь писала
// за конец массива по чужой памяти.
DebugEvent g_debugQ[256];
volatile u8 g_debugHead = 0, g_debugTail = 0;

u8 curMods() {
    return (u8)(((g_lshift || g_rshift) ? M_SHIFT : 0) | (g_ctrl ? M_CTRL : 0) |
                (g_alt ? M_ALT : 0) | (g_super ? M_SUPER : 0));
}

void push(u32 cp, u16 key, bool down) {
    u64 fl;
    asm volatile("pushfq; pop %0; cli" : "=r"(fl) :: "memory");
    u8 next = (u8)(g_head + 1);
    if (next != g_tail) {
        g_q[g_head] = { cp, key, curMods(), (u8)(down ? 1 : 0) };
        g_head = next;
    }
    if (fl & (1u << 9)) asm volatile("sti" ::: "memory");
}

void pushDebug(u8 code, bool release, bool extended, u16 key) {
    u64 fl;
    asm volatile("pushfq; pop %0; cli" : "=r"(fl) :: "memory");
    u8 next = (u8)(g_debugHead + 1);
    if (next != g_debugTail) {
        g_debugQ[g_debugHead] = { code, (u8)((extended ? 1 : 0) | (release ? 2 : 0)), key };
        g_debugHead = next;
    }
    if (fl & (1u << 9)) asm volatile("sti" ::: "memory");
}

bool isLetter(u32 cp) {
    return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') ||
           (cp >= 0x410 && cp <= 0x44F) || cp == 0x401 || cp == 0x451;
}

void doToggle() {
    g_layout = (g_layout == Layout::US) ? Layout::RU : Layout::US;
    g_layoutChanged = true;
}

void processKey(u8 code, bool release, bool extended) {
    bool down = !release;

    if (!extended && (code == 0x2A || code == 0x36)) {
        bool wasAlt = g_alt;
        if (code == 0x2A) g_lshift = down; else g_rshift = down;
        if (down && wasAlt) g_comboArmed = true;
        if (release && g_comboArmed) { g_comboArmed = false; doToggle(); }
        push(0, K_SHIFT, down);
        return;
    }
    if (extended && (code == 0x2A || code == 0x36)) return;
    if (code == 0x1D) { g_ctrl = down; g_comboArmed = false; push(0, K_CTRL, down); return; }
    if (code == 0x38) {
        bool wasShift = g_lshift || g_rshift;
        g_alt = down;
        if (down && wasShift) g_comboArmed = true;
        if (release && g_comboArmed) { g_comboArmed = false; doToggle(); }
        push(0, K_ALT, down);
        return;
    }
    if (extended && (code == 0x5B || code == 0x5C)) { g_super = down; g_comboArmed = false; push(0, K_SUPER, down); return; }
    if (!extended && code == 0x3A) { if (down) g_caps = !g_caps; push(0, K_CAPS, down); return; }
    if (down) g_comboArmed = false;

    u16 key = K_NONE;
    u32 cp = 0;
    if (extended) {
        switch (code) {
            case 0x1C: key = K_ENTER; cp = '\n'; break;
            case 0x35: key = '/'; cp = '/'; break;
            case 0x48: key = K_UP; break;
            case 0x50: key = K_DOWN; break;
            case 0x4B: key = K_LEFT; break;
            case 0x4D: key = K_RIGHT; break;
            case 0x47: key = K_HOME; break;
            case 0x4F: key = K_END; break;
            case 0x49: key = K_PGUP; break;
            case 0x51: key = K_PGDN; break;
            case 0x52: key = K_INSERT; break;
            case 0x53: key = K_DELETE; break;
            case 0x5D: key = K_MENU; break;
            case 0x20: key = K_MUTE; break;
            case 0x2E: key = K_VOLDOWN; break;
            case 0x30: key = K_VOLUP; break;
            case 0x22: key = K_PLAY; break;
            case 0x24: key = K_STOPMEDIA; break;
            case 0x10: key = K_PREV; break;
            case 0x19: key = K_NEXT; break;
            case 0x37: key = K_PRINT; break;
            case 0x21: key = K_CALC; break;
            default:
                // Незнакомая кнопка на корпусе: код в журнал, по разу на код. Так по
                // фото dmesg видно, что шлют кнопки громкости на очередном ноутбуке.
                if (!release && !g_unknownSeen[code]) g_unknownSeen[code] = 1;
                pushDebug(code, release, extended, K_NONE);
                return;
        }
    } else {
        switch (code) {
            case 0x01: key = K_ESC; cp = 27; break;
            case 0x1C: key = K_ENTER; cp = '\n'; break;
            case 0x0F: key = K_TAB; cp = '\t'; break;
            case 0x0E: key = K_BACKSPACE; cp = 8; break;
            case 0x57: key = K_F11; break;
            case 0x58: key = K_F12; break;

            case 0x47: key = '7'; cp = '7'; break;
            case 0x48: key = '8'; cp = '8'; break;
            case 0x49: key = '9'; cp = '9'; break;
            case 0x4A: key = '-'; cp = '-'; break;
            case 0x4B: key = '4'; cp = '4'; break;
            case 0x4C: key = '5'; cp = '5'; break;
            case 0x4D: key = '6'; cp = '6'; break;
            case 0x4E: key = '+'; cp = '+'; break;
            case 0x4F: key = '1'; cp = '1'; break;
            case 0x50: key = '2'; cp = '2'; break;
            case 0x51: key = '3'; cp = '3'; break;
            case 0x52: key = '0'; cp = '0'; break;
            case 0x53: key = '.'; cp = (g_layout == Layout::RU) ? ',' : '.'; break;
            case 0x37: key = '*'; cp = '*'; break;
            default:
                if (code >= 0x3B && code <= 0x44) { key = (u16)(K_F1 + (code - 0x3B)); break; }
                if (code >= N) return;
                key = (u16)us_lower[code];
                if (!key) return;
                {
                    const u32* lower = (g_layout == Layout::RU) ? ru_lower : us_lower;
                    const u32* upper = (g_layout == Layout::RU) ? ru_upper : us_upper;
                    bool shifted = g_lshift || g_rshift;
                    if (g_caps && isLetter(lower[code])) shifted = !shifted;
                    cp = shifted ? upper[code] : lower[code];
                }
                break;
        }
    }

    if (g_ctrl || g_alt || g_super) {
        if (key != K_ENTER && key != K_TAB && key != K_BACKSPACE && key != K_ESC) cp = 0;
    }
    push(cp, key, down);
    pushDebug(code, release, extended, key);
}

volatile u8 g_ledState = 0;
volatile u8 g_ledShown = 0xFF;
u64 g_ledAt = 0;

void onIrq(yvak::interrupts::Registers*) {
    u8 sc = inb(0x60);
    if (sc == 0xFA || sc == 0xFE) {
        if (sc == 0xFA && g_ledState == 1) g_ledState = 2;
        else if (sc == 0xFA && g_ledState == 3) g_ledState = 0;
        else if (sc == 0xFE) g_ledState = 0;
        return;
    }
    static bool extended = false;
    if (sc == 0xE0) { extended = true; return; }
    if (sc == 0xE1) return;
    bool release = sc & 0x80;
    processKey(sc & 0x7F, release, extended);
    extended = false;
}

u8 g_usb2set1[256] = {0};
void initUsbMap() {
    static const u8 letters[26] = {
        0x1E,0x30,0x2E,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,0x32,
        0x31,0x18,0x19,0x10,0x13,0x1F,0x14,0x16,0x2F,0x11,0x2D,0x15,0x2C };
    for (int i = 0; i < 26; ++i) g_usb2set1[0x04 + i] = letters[i];
    static const u8 digits[10] = { 0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B };
    for (int i = 0; i < 10; ++i) g_usb2set1[0x1E + i] = digits[i];
    g_usb2set1[0x28] = 0x1C;
    g_usb2set1[0x29] = 0x01;
    g_usb2set1[0x2A] = 0x0E;
    g_usb2set1[0x2B] = 0x0F;
    g_usb2set1[0x2C] = 0x39;
    g_usb2set1[0x2D] = 0x0C; g_usb2set1[0x2E] = 0x0D;
    g_usb2set1[0x2F] = 0x1A; g_usb2set1[0x30] = 0x1B;
    g_usb2set1[0x31] = 0x2B;
    g_usb2set1[0x32] = 0x2B;
    g_usb2set1[0x33] = 0x27; g_usb2set1[0x34] = 0x28;
    g_usb2set1[0x35] = 0x29;
    g_usb2set1[0x36] = 0x33; g_usb2set1[0x37] = 0x34; g_usb2set1[0x38] = 0x35;
    g_usb2set1[0x39] = 0x3A;
    for (int i = 0; i < 10; ++i) g_usb2set1[0x3A + i] = (u8)(0x3B + i);
    g_usb2set1[0x44] = 0x57; g_usb2set1[0x45] = 0x58;
    g_usb2set1[0x46] = 0x80 | 0x37;
    g_usb2set1[0x49] = 0x80 | 0x52;
    g_usb2set1[0x4A] = 0x80 | 0x47;
    g_usb2set1[0x4B] = 0x80 | 0x49;
    g_usb2set1[0x4C] = 0x80 | 0x53;
    g_usb2set1[0x4D] = 0x80 | 0x4F;
    g_usb2set1[0x4E] = 0x80 | 0x51;
    g_usb2set1[0x4F] = 0x80 | 0x4D;
    g_usb2set1[0x50] = 0x80 | 0x4B;
    g_usb2set1[0x51] = 0x80 | 0x50;
    g_usb2set1[0x52] = 0x80 | 0x48;
    g_usb2set1[0x54] = 0x80 | 0x35;
    g_usb2set1[0x55] = 0x37;
    g_usb2set1[0x56] = 0x4A;
    g_usb2set1[0x57] = 0x4E;
    g_usb2set1[0x58] = 0x80 | 0x1C;
    static const u8 kp[10] = { 0x4F,0x50,0x51,0x4B,0x4C,0x4D,0x47,0x48,0x49,0x52 };
    for (int i = 0; i < 10; ++i) g_usb2set1[0x59 + i] = kp[i];
    g_usb2set1[0x63] = 0x53;
    g_usb2set1[0x64] = 0x2B;
    g_usb2set1[0x65] = 0x80 | 0x5D;
}

volatile u8  g_repCode = 0;
volatile u64 g_repAt = 0;
u8 g_usbPrevious[8] = {};

u64 nowMs() { u64 hz = pit::hz() ? pit::hz() : 1000; return pit::ticks() * 1000 / hz; }

void usbKey(u8 m, bool release) {
    processKey(m & 0x7F, release, (m & 0x80) != 0);
}
}

void init() {
    using namespace yvak::interrupts;
    initUsbMap();
    registerHandler(32 + 1, onIrq);
    pic::setMask(1, false);
}

// Экранная клавиатура жмёт те же скан-коды, что и настоящая: раскладка, Shift, Caps и
// сочетания работают одинаково.
void injectScancode(u8 code, bool release, bool extended) {
    u64 fl;
    asm volatile("pushfq; pop %0; cli" : "=r"(fl) :: "memory");
    processKey(code, release, extended);
    if (fl & (1u << 9)) asm volatile("sti" ::: "memory");
}

u32 labelFor(u8 code, bool shifted) {
    if (code >= N) return 0;
    const u32* lower = (g_layout == Layout::RU) ? ru_lower : us_lower;
    const u32* upper = (g_layout == Layout::RU) ? ru_upper : us_upper;
    if (g_caps && isLetter(lower[code])) shifted = !shifted;
    return shifted ? upper[code] : lower[code];
}

bool capsOn() { return g_caps; }

void usbReport(const u8* r, u8* previous) {
    u8* prev = previous ? previous : g_usbPrevious;
    static const u8 modBit[8]  = { 0x01, 0x10, 0x02, 0x20, 0x04, 0x40, 0x08, 0x80 };
    static const u8 modCode[8] = { 0x1D, 0x1D, 0x2A, 0x36, 0x38, 0x38, 0x80 | 0x5B, 0x80 | 0x5C };
    for (int m = 0; m < 8; ++m) {
        bool now = r[0] & modBit[m], was = prev[0] & modBit[m];
        if (now != was) usbKey(modCode[m], !now);
    }
    for (int i = 2; i < 8; ++i) {
        u8 u = prev[i]; if (!u) continue;
        bool still = false;
        for (int j = 2; j < 8; ++j) if (r[j] == u) { still = true; break; }
        if (!still && g_usb2set1[u]) {
            usbKey(g_usb2set1[u], true);
            if (g_repCode == g_usb2set1[u]) g_repCode = 0;
        }
    }
    for (int i = 2; i < 8; ++i) {
        u8 u = r[i]; if (!u || u == 1) continue;
        bool old = false;
        for (int j = 2; j < 8; ++j) if (prev[j] == u) { old = true; break; }
        if (old || !g_usb2set1[u]) continue;
        usbKey(g_usb2set1[u], false);
        g_repCode = g_usb2set1[u];
        g_repAt = nowMs() + 450;
    }
    for (int i = 0; i < 8; ++i) prev[i] = r[i];
}

void usbReset(u8* previous) {
    u8* prev = previous ? previous : g_usbPrevious;
    static const u8 modBit[8]  = { 0x01, 0x10, 0x02, 0x20, 0x04, 0x40, 0x08, 0x80 };
    static const u8 modCode[8] = { 0x1D, 0x1D, 0x2A, 0x36, 0x38, 0x38, 0x80 | 0x5B, 0x80 | 0x5C };
    // У отключённого HID не будет отчёта с отпусканием. Синтезируем его сами,
    // чтобы Ctrl/Alt/Shift и обычная клавиша не переживали переподключение.
    for (int m = 0; m < 8; ++m)
        if (prev[0] & modBit[m]) usbKey(modCode[m], true);
    for (int i = 2; i < 8; ++i)
        if (prev[i] && g_usb2set1[prev[i]]) usbKey(g_usb2set1[prev[i]], true);
    for (int i = 0; i < 8; ++i) prev[i] = 0;
    g_repCode = 0;
}

void ledsTick() {
    u8 want = leds();
    u64 t = nowMs();
    if (g_ledState && t - g_ledAt > 100) g_ledState = 0;
    if (g_ledState == 0 && want != g_ledShown) {
        g_ledShown = want;
        g_ledState = 1; g_ledAt = t;
        ps2::waitWrite(); outb(0x60, 0xED);
    } else if (g_ledState == 2) {
        g_ledState = 3; g_ledAt = t;

        ps2::waitWrite(); outb(0x60, (u8)((want & LED_CAPS) ? 4 : 0) | ((want & LED_NUM) ? 2 : 0));
    }
}

void tick() {
    for (int c = 0; c < 128; ++c)
        if (g_unknownSeen[c] == 1) { g_unknownSeen[c] = 2; klog::f("клавиатура: незнакомый код E0 %02x\n", c); }
    ledsTick();
    u8 c = g_repCode;
    if (!c) return;
    u64 t = nowMs();
    if (t < g_repAt) return;
    g_repAt = t + 33;
    usbKey(c, false);
}

bool pollEvent(Event& e) {
    if (g_tail == g_head) return false;
    e = g_q[g_tail];
    g_tail = (u8)(g_tail + 1);
    return true;
}

bool pollDebugEvent(DebugEvent& e) {
    if (g_debugTail == g_debugHead) return false;
    e = g_debugQ[g_debugTail];
    g_debugTail = (u8)(g_debugTail + 1);
    return true;
}

void clearDebugEvents() {
    u64 fl;
    asm volatile("pushfq; pop %0; cli" : "=r"(fl) :: "memory");
    g_debugTail = g_debugHead;
    if (fl & (1u << 9)) asm volatile("sti" ::: "memory");
}

u8 mods() { return curMods(); }
u8 leds() { return g_caps ? LED_CAPS : 0; }

Layout layout() { return g_layout; }
void setLayout(Layout l) { if (g_layout != l) { g_layout = l; g_layoutChanged = true; } }
void toggleLayout() { doToggle(); }

bool consumeLayoutChange() {
    if (!g_layoutChanged) return false;
    g_layoutChanged = false;
    return true;
}

u32 legacyCode(const Event& e) {
    switch (e.key) {
        case K_LEFT: return KEY_LEFT;
        case K_RIGHT: return KEY_RIGHT;
        case K_UP: return KEY_UP;
        case K_DOWN: return KEY_DOWN;
        case K_HOME: return KEY_HOME;
        case K_END: return KEY_END;
        case K_DELETE: return KEY_DELETE;
        case K_PGUP: return KEY_PGUP;
        case K_PGDN: return KEY_PGDN;
        default: break;
    }
    return e.cp;
}
}
