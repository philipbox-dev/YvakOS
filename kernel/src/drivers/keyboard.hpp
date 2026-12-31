// ЫвакОС - драйвер клавиатуры PS/2 (scancode set 1) + USB HID, раскладки (layouts.hpp).

#pragma once
#include "../types.h"

namespace yvak::keyboard {
enum Key : yvak::u16 {
    K_NONE = 0,
    K_ESC = 0x100, K_ENTER, K_TAB, K_BACKSPACE, K_DELETE, K_INSERT,
    K_LEFT, K_RIGHT, K_UP, K_DOWN, K_HOME, K_END, K_PGUP, K_PGDN,
    K_F1, K_F2, K_F3, K_F4, K_F5, K_F6, K_F7, K_F8, K_F9, K_F10, K_F11, K_F12,
    K_SUPER, K_MENU, K_PRINT, K_CAPS, K_SHIFT, K_CTRL, K_ALT,
    // Отдельные кнопки на корпусе: громкость и управление проигрыванием.
    K_VOLUP, K_VOLDOWN, K_MUTE, K_PLAY, K_STOPMEDIA, K_PREV, K_NEXT,
    K_CALC,
    K_SPACE = ' ',
};

enum Mod : yvak::u8 { M_SHIFT = 1, M_CTRL = 2, M_ALT = 4, M_SUPER = 8 };

struct Event {
    yvak::u32 cp;
    yvak::u16 key;
    yvak::u8  mods;
    yvak::u8  down;
};

// Сырые события для встроенной проверки аппаратных кнопок. Они записываются
// сразу после разбора байта PS/2 (и после приведения USB к set 1), до глобальных
// сочетаний окон и до отбрасывания неизвестного кода.
struct DebugEvent {
    yvak::u8 code;
    yvak::u8 flags;       // bit 0: E0, bit 1: отпускание
    yvak::u16 key;        // результат перевода; K_NONE для неизвестного кода
};

void init();
bool pollEvent(Event& out);
bool pollDebugEvent(DebugEvent& out);
void clearDebugEvents();
yvak::u8 mods();
enum Led : yvak::u8 { LED_NUM = 1, LED_CAPS = 2, LED_SCROLL = 4 };
yvak::u8 leds();

namespace layouts { struct Layout; }
// Включённые раскладки по порядку: переключение идёт по кругу, при входе берётся первая.
constexpr int MAX_LAYOUTS = 8;
int layoutCount();
int layoutAt(int i);                    // номер в layouts::get
int layoutIndex();                      // какая из включённых сейчас
const layouts::Layout& layout();
void setLayouts(const int* list, int n);
void selectLayout(int i);
void toggleLayout();

enum SwitchBy : yvak::u8 { SW_ALT_SHIFT, SW_CTRL_SHIFT, SW_BOTH, SW_CAPS, SW_RIGHT_CTRL, SW_HOTKEY };
enum CapsRole : yvak::u8 { CAPS_LOCK, CAPS_CTRL, CAPS_ESC, CAPS_BACKSPACE, CAPS_NONE };
enum RightAlt : yvak::u8 { RALT_AUTO, RALT_THIRD, RALT_ALT };
struct Options {
    yvak::u8 switchBy = SW_ALT_SHIFT, caps = CAPS_LOCK, rightAlt = RALT_AUTO;
    bool numLock = true;
    yvak::u32 delayMs = 450, periodMs = 33;   // period 0 - зажатая клавиша не повторяется
};
void setOptions(const Options& o);
bool consumeLayoutChange();

// Для каждого USB-интерфейса хранится свой предыдущий отчёт. Иначе два HID
// устройства, а также переподключение одного устройства, могли оставить
// модификатор в состоянии "зажат".
void usbReport(const yvak::u8* report, yvak::u8* previous = nullptr);
void usbReset(yvak::u8* previous = nullptr);
// Кнопки мультимедиа (коды E0 набора 1, 0 - пусто). previous - что было нажато в прошлый раз.
constexpr int USB_MEDIA = 4;
void usbMedia(const yvak::u8* codes, yvak::u8* previous);
// Экранная клавиатура: скан-код набора 1, как от PS/2.
void injectScancode(yvak::u8 code, bool release, bool extended);
yvak::u32 labelFor(yvak::u8 code, bool shifted);   // символ клавиши в текущей раскладке
bool capsOn();

void tick();

constexpr yvak::u32 KEY_LEFT   = 0xE000;
constexpr yvak::u32 KEY_RIGHT  = 0xE001;
constexpr yvak::u32 KEY_UP     = 0xE002;
constexpr yvak::u32 KEY_DOWN   = 0xE003;
constexpr yvak::u32 KEY_HOME   = 0xE004;
constexpr yvak::u32 KEY_END    = 0xE005;
constexpr yvak::u32 KEY_DELETE = 0xE006;
constexpr yvak::u32 KEY_PGUP   = 0xE007;
constexpr yvak::u32 KEY_PGDN   = 0xE008;

yvak::u32 legacyCode(const Event& e);
}
