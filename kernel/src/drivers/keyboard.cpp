// ЫвакОС - драйвер клавиатуры PS/2.

#include "keyboard.hpp"
#include "layouts.hpp"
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
constexpr u8 ISO_CODE = 0x56;            // лишняя клавиша у левого Shift, на клавиатурах США её нет
constexpr u16 ISO_KEY = '<';

// Знак места клавиши: по нему работают сочетания в нелатинских раскладках.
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
volatile bool g_lshift = false, g_rshift = false, g_alt = false, g_super = false, g_caps = false;
// Ctrl бывает левый, правый и на месте Caps Lock: отпускание одного не должно отпускать другой.
enum CtrlBit : u8 { CTRL_LEFT = 1, CTRL_RIGHT = 2, CTRL_CAPS = 4 };
volatile u8 g_ctrlBits = 0;
volatile bool g_altGr = false, g_num = true, g_numTouched = false;
u8 g_down[32] = {};                      // какие клавиши зажаты: бит на код, вторая половина - E0
u32 g_dead = 0;                          // мёртвая клавиша ждёт букву
Options g_opt;
int g_list[MAX_LAYOUTS] = { 0 };
volatile int g_listN = 1, g_cur = 0;
volatile bool g_layoutChanged = false, g_ratePending = false;
// Незнакомые коды E0: 1 - пришёл, ждёт записи в журнал (из прерывания журнал не трогаем), 2 - записан.
volatile u8 g_unknownSeen[128] = {};

bool g_comboArmed = false;               // Shift и Alt (или Ctrl) зажаты вместе и больше ничего
bool g_rctrlAlone = false;

Event g_q[256];
volatile u8 g_head = 0, g_tail = 0;
// 256 мест: индексы u8 заворачиваются сами. Было 128, и после 128 нажатий очередь писала
// за конец массива по чужой памяти.
DebugEvent g_debugQ[256];
volatile u8 g_debugHead = 0, g_debugTail = 0;

u8 curMods() {
    return (u8)(((g_lshift || g_rshift) ? M_SHIFT : 0) | (g_ctrlBits ? M_CTRL : 0) |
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

const layouts::Layout& current() { return layouts::get(g_list[g_cur]); }

void doToggle() {
    if (g_listN < 2) return;
    g_cur = (g_cur + 1) % g_listN;
    g_dead = 0;
    g_layoutChanged = true;
}

// Отметить клавишу; true, если она уже была зажата (автоповтор PS/2).
bool markDown(u8 code, bool extended, bool down) {
    const u8 i = (u8)(code | (extended ? 0x80 : 0)), bit = (u8)(1u << (i & 7));
    const bool was = g_down[i >> 3] & bit;
    g_down[i >> 3] = (u8)(down ? g_down[i >> 3] | bit : g_down[i >> 3] & ~bit);
    return was && down;
}

// Пара Shift+Alt или Shift+Ctrl переключает раскладку, когда её отпустили, ничего больше не нажав.
void comboCheck(bool down) {
    const bool shift = g_lshift || g_rshift;
    const bool byAlt = g_opt.switchBy == SW_ALT_SHIFT || g_opt.switchBy == SW_BOTH;
    const bool byCtrl = g_opt.switchBy == SW_CTRL_SHIFT || g_opt.switchBy == SW_BOTH;
    if (down) {
        const bool alt = byAlt && g_alt && !g_ctrlBits, ctrl = byCtrl && g_ctrlBits && !g_alt;
        g_comboArmed = shift && (alt || ctrl) && !g_super;
    } else if (g_comboArmed) { g_comboArmed = false; doToggle(); }
}

void setCtrl(u8 bit, bool down) {
    g_ctrlBits = (u8)(down ? g_ctrlBits | bit : g_ctrlBits & ~bit);
    comboCheck(down);
    push(0, K_CTRL, down);
}

bool altGrOn() {
    return g_opt.rightAlt == RALT_THIRD || (g_opt.rightAlt == RALT_AUTO && current().altGr);
}

// Shift, Ctrl, Alt, Win, Caps и Num Lock. true - клавиша разобрана целиком.
bool processModifier(u8 code, bool down, bool extended, bool repeat) {
    if (code == 0x2A || code == 0x36) {
        if (extended) return true;
        if (code == 0x2A) g_lshift = down; else g_rshift = down;
        comboCheck(down);
        push(0, K_SHIFT, down);
        return true;
    }
    if (code == 0x1D) {
        if (extended && g_opt.switchBy == SW_RIGHT_CTRL) {
            if (down && !repeat) g_rctrlAlone = true;
            else if (!down && g_rctrlAlone) { g_rctrlAlone = false; doToggle(); }
        }
        setCtrl(extended ? CTRL_RIGHT : CTRL_LEFT, down);
        return true;
    }
    if (code == 0x38) {
        // Отпускание сверяю с тем, что было нажато: раскладку могли сменить с зажатой клавишей.
        if (extended && (down ? altGrOn() && !g_alt : g_altGr)) { g_altGr = down; return true; }
        g_alt = down;
        comboCheck(down);
        push(0, K_ALT, down);
        return true;
    }
    if (extended && (code == 0x5B || code == 0x5C)) { g_super = down; g_comboArmed = false; push(0, K_SUPER, down); return true; }
    if (extended) return false;
    if (code == 0x45) {
        if (down && !repeat) { g_num = !g_num; g_numTouched = true; }
        return true;
    }
    if (code != 0x3A) return false;
    if (g_opt.switchBy == SW_CAPS && !g_lshift && !g_rshift) { if (down && !repeat) doToggle(); return true; }
    if (g_opt.caps == CAPS_CTRL) { setCtrl(CTRL_CAPS, down); return true; }
    if (g_opt.caps == CAPS_NONE) return true;
    if (down && !repeat) g_caps = !g_caps;
    push(0, K_CAPS, down);
    return true;
}

// Цифровой блок с погашенным Num Lock: стрелки и переходы вместо цифр.
u16 padKey(u8 code) {
    static const u16 keys[] = { K_HOME, K_UP, K_PGUP, 0, K_LEFT, K_NONE, K_RIGHT, 0, K_END, K_DOWN, K_PGDN, K_INSERT, K_DELETE };
    return code >= 0x47 && code <= 0x53 ? keys[code - 0x47] : (u16)0;
}

// Знак с учётом мёртвой клавиши, нажатой перед ним. Ноль - печатать пока нечего.
u32 withAccent(u32 cp, bool down) {
    if (!down) return layouts::dead(cp) ? 0 : cp;
    if (!g_dead) {
        if (!layouts::dead(cp)) return cp;
        g_dead = cp;
        return 0;
    }
    if (!cp) return 0;
    u32 first = 0;
    const u32 got = layouts::compose(g_dead, cp, first);
    g_dead = 0;
    if (first) { push(first, K_NONE, true); push(first, K_NONE, false); }
    return got;
}

void processKey(u8 code, bool release, bool extended) {
    const bool down = !release, repeat = markDown(code, extended, down);
    if (repeat && !g_opt.periodMs) return;
    if (!extended && code == 0x3A && g_opt.switchBy != SW_CAPS) {
        if (g_opt.caps == CAPS_ESC) code = 0x01;
        else if (g_opt.caps == CAPS_BACKSPACE) code = 0x0E;
    }
    if (processModifier(code, down, extended, repeat)) return;
    if (down) g_rctrlAlone = false;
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
            case 0x53: key = '.'; cp = current().decimal; break;
            case 0x37: key = '*'; cp = '*'; break;
            default:
                if (code >= 0x3B && code <= 0x44) { key = (u16)(K_F1 + (code - 0x3B)); break; }
                key = code == ISO_CODE ? (u16)ISO_KEY : code < N ? (u16)us_lower[code] : (u16)0;
                if (!key) return;
                key = layouts::shortcut(current(), code, key);
                cp = layouts::symbol(current(), code, (g_altGr ? layouts::ALTGR : 0) | (g_lshift || g_rshift ? layouts::SHIFTED : 0), g_caps);
                break;
        }
    }

    if (!extended && !g_num) if (const u16 pad = padKey(code)) { key = pad; cp = 0; if (key == K_NONE) return; }
    if (g_dead && down && (key == K_BACKSPACE || key == K_ESC)) { g_dead = 0; return; }   // передумали

    if (g_ctrlBits || g_alt || g_super) {
        if (key != K_ENTER && key != K_TAB && key != K_BACKSPACE && key != K_ESC) cp = 0;
    }
    cp = withAccent(cp, down);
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
    static u8 skip = 0;
    if (sc == 0xE1) { skip = 2; return; }     // Pause: E1 1D 45, иначе это Ctrl и Num Lock
    if (skip) { --skip; return; }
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
    g_usb2set1[0x53] = 0x45;
    g_usb2set1[0x54] = 0x80 | 0x35;
    g_usb2set1[0x55] = 0x37;
    g_usb2set1[0x56] = 0x4A;
    g_usb2set1[0x57] = 0x4E;
    g_usb2set1[0x58] = 0x80 | 0x1C;
    static const u8 kp[10] = { 0x4F,0x50,0x51,0x4B,0x4C,0x4D,0x47,0x48,0x49,0x52 };
    for (int i = 0; i < 10; ++i) g_usb2set1[0x59 + i] = kp[i];
    g_usb2set1[0x63] = 0x53;
    g_usb2set1[0x64] = ISO_CODE;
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
    return layouts::accent(layouts::symbol(current(), code, (g_altGr ? layouts::ALTGR : 0) | (shifted ? layouts::SHIFTED : 0), g_caps));
}

bool capsOn() { return g_caps; }

void usbReport(const u8* r, u8* previous) {
    u8* prev = previous ? previous : g_usbPrevious;
    static const u8 modBit[8]  = { 0x01, 0x10, 0x02, 0x20, 0x04, 0x40, 0x08, 0x80 };
    static const u8 modCode[8] = { 0x1D, 0x80 | 0x1D, 0x2A, 0x36, 0x38, 0x80 | 0x38, 0x80 | 0x5B, 0x80 | 0x5C };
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
        g_repAt = nowMs() + g_opt.delayMs;
    }
    for (int i = 0; i < 8; ++i) prev[i] = r[i];
}

void usbMedia(const u8* codes, u8* prev) {
    auto has = [](const u8* a, u8 c) { for (int i = 0; i < USB_MEDIA; ++i) if (a[i] == c) return true; return false; };
    for (int i = 0; i < USB_MEDIA; ++i) if (prev[i] && !has(codes, prev[i])) {
        usbKey(prev[i] | 0x80, true);
        if (g_repCode == (prev[i] | 0x80)) g_repCode = 0;
    }
    for (int i = 0; i < USB_MEDIA; ++i) if (codes[i] && !has(prev, codes[i])) {
        usbKey(codes[i] | 0x80, false);
        // Повторяется только громкость: плеер от удержания мигал бы паузой.
        if (codes[i] == 0x30 || codes[i] == 0x2E) { g_repCode = codes[i] | 0x80; g_repAt = nowMs() + g_opt.delayMs; }
    }
    for (int i = 0; i < USB_MEDIA; ++i) prev[i] = codes[i];
}

void usbReset(u8* previous) {
    u8* prev = previous ? previous : g_usbPrevious;
    static const u8 modBit[8]  = { 0x01, 0x10, 0x02, 0x20, 0x04, 0x40, 0x08, 0x80 };
    static const u8 modCode[8] = { 0x1D, 0x80 | 0x1D, 0x2A, 0x36, 0x38, 0x80 | 0x38, 0x80 | 0x5B, 0x80 | 0x5C };
    // У отключённого HID не будет отчёта с отпусканием. Синтезируем его сами,
    // чтобы Ctrl/Alt/Shift и обычная клавиша не переживали переподключение.
    for (int m = 0; m < 8; ++m)
        if (prev[0] & modBit[m]) usbKey(modCode[m], true);
    for (int i = 2; i < 8; ++i)
        if (prev[i] && g_usb2set1[prev[i]]) usbKey(g_usb2set1[prev[i]], true);
    for (int i = 0; i < 8; ++i) prev[i] = 0;
    g_repCode = 0;
}

// Клавиатура PS/2 повторяет сама. Байт команды F3: биты 5-6 задержка (250 мс на шаг),
// остальное шаг повтора (8 + младшие три бита) * 2^следующие два * 4,17 мс.
u8 typematic() {
    if (!g_opt.periodMs) return 0x7F;
    const u32 d = g_opt.delayMs < 375 ? 0 : g_opt.delayMs < 625 ? 1 : g_opt.delayMs < 875 ? 2 : 3;
    u32 best = 0, bestDiff = ~0u;
    for (u32 v = 0; v < 32; ++v) {
        const u32 us = (8 + (v & 7)) * (1u << (v >> 3)) * 4170, want = g_opt.periodMs * 1000;
        const u32 diff = us > want ? us - want : want - us;
        if (diff < bestDiff) { bestDiff = diff; best = v; }
    }
    return (u8)(d << 5 | best);
}

// На старых ноутбуках огонёк Num Lock превращает часть букв в цифры, поэтому встроенной
// клавиатуре он уходит, только если человек сам нажал Num Lock.
u8 ps2Leds() { return (u8)(leds() & (g_numTouched ? 0xFF : ~LED_NUM)); }

void ledsTick() {
    static u8 command = 0, value = 0;
    const u64 t = nowMs();
    if (g_ledState && t - g_ledAt > 100) g_ledState = 0;
    if (g_ledState == 0) {
        const u8 want = ps2Leds();
        if (g_ratePending) { g_ratePending = false; command = 0xF3; value = typematic(); }
        else if (want != g_ledShown) { g_ledShown = want; command = 0xED; value = (u8)(((want & LED_CAPS) ? 4 : 0) | ((want & LED_NUM) ? 2 : 0)); }
        else return;
        g_ledState = 1; g_ledAt = t;
        ps2::waitWrite(); outb(0x60, command);
    } else if (g_ledState == 2) {
        g_ledState = 3; g_ledAt = t;
        ps2::waitWrite(); outb(0x60, value);
    }
}

void tick() {
    for (int c = 0; c < 128; ++c)
        if (g_unknownSeen[c] == 1) { g_unknownSeen[c] = 2; klog::f("клавиатура: незнакомый код E0 %02x\n", c); }
    ledsTick();
    u8 c = g_repCode;
    if (!c || !g_opt.periodMs) return;
    u64 t = nowMs();
    if (t < g_repAt) return;
    g_repAt = t + g_opt.periodMs;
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
u8 leds() { return (u8)((g_caps ? LED_CAPS : 0) | (g_num ? LED_NUM : 0)); }

int layoutCount() { return g_listN; }
int layoutAt(int i) { return g_list[i >= 0 && i < g_listN ? i : 0]; }
int layoutIndex() { return g_cur; }
const layouts::Layout& layout() { return current(); }

void setLayouts(const int* list, int n) {
    if (n < 1) return;
    if (n > MAX_LAYOUTS) n = MAX_LAYOUTS;
    u64 fl;
    asm volatile("pushfq; pop %0; cli" : "=r"(fl) :: "memory");
    const int was = g_list[g_cur];
    g_listN = n; g_cur = 0; g_dead = 0;
    for (int i = 0; i < n; ++i) { g_list[i] = list[i]; if (list[i] == was) g_cur = i; }
    g_layoutChanged = true;
    if (fl & (1u << 9)) asm volatile("sti" ::: "memory");
}

void selectLayout(int i) {
    if (i < 0 || i >= g_listN || i == g_cur) return;
    g_cur = i; g_dead = 0;
    g_layoutChanged = true;
}
void toggleLayout() { doToggle(); }

void setOptions(const Options& o) {
    if (o.delayMs != g_opt.delayMs || o.periodMs != g_opt.periodMs) g_ratePending = true;
    if (o.caps != CAPS_LOCK) g_caps = false;
    if (o.numLock != g_opt.numLock) g_num = o.numLock;
    g_ctrlBits = (u8)(g_ctrlBits & ~CTRL_CAPS);
    g_opt = o;
}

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
