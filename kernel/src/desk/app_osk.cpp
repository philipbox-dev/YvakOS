// ЫвакОС - экранная клавиатура для сенсорного экрана. Окно не забирает фокус: буквы
// уходят в то окно, где сейчас ввод. Клавиши жмутся настоящими скан-кодами
// (keyboard::injectScancode), поэтому раскладка, Caps и сочетания те же, что у обычной.
// Shift, Ctrl, Alt и Win залипают на одно нажатие, как на телефоне.
#include "applist.hpp"
#include "../drivers/keyboard.hpp"
#include "../ui/text.hpp"

namespace yvak::desk {
namespace {
enum Special : u8 { S_NONE, S_SHIFT, S_CTRL, S_ALT, S_WIN, S_LANG, S_HIDE };

struct Key {
    u8 code;           // скан-код набора 1
    bool ext;          // с префиксом E0
    const char* label; // своя подпись; nullptr - символ из раскладки
    const char* icon;  // значок вместо подписи
    u8 special;
    u8 width;          // в четвертях обычной клавиши
};

constexpr int ROWS = 5, MAX_KEYS = 15;
const Key LAYOUT[ROWS][MAX_KEYS] = {
    { {0x29,0,nullptr,nullptr,0,4}, {0x02,0,nullptr,nullptr,0,4}, {0x03,0,nullptr,nullptr,0,4}, {0x04,0,nullptr,nullptr,0,4},
      {0x05,0,nullptr,nullptr,0,4}, {0x06,0,nullptr,nullptr,0,4}, {0x07,0,nullptr,nullptr,0,4}, {0x08,0,nullptr,nullptr,0,4},
      {0x09,0,nullptr,nullptr,0,4}, {0x0A,0,nullptr,nullptr,0,4}, {0x0B,0,nullptr,nullptr,0,4}, {0x0C,0,nullptr,nullptr,0,4},
      {0x0D,0,nullptr,nullptr,0,4}, {0x0E,0,nullptr,"delete",0,8} },
    { {0x0F,0,"Tab",nullptr,0,6}, {0x10,0,nullptr,nullptr,0,4}, {0x11,0,nullptr,nullptr,0,4}, {0x12,0,nullptr,nullptr,0,4},
      {0x13,0,nullptr,nullptr,0,4}, {0x14,0,nullptr,nullptr,0,4}, {0x15,0,nullptr,nullptr,0,4}, {0x16,0,nullptr,nullptr,0,4},
      {0x17,0,nullptr,nullptr,0,4}, {0x18,0,nullptr,nullptr,0,4}, {0x19,0,nullptr,nullptr,0,4}, {0x1A,0,nullptr,nullptr,0,4},
      {0x1B,0,nullptr,nullptr,0,4}, {0x2B,0,nullptr,nullptr,0,6} },
    { {0x3A,0,"Caps",nullptr,0,7}, {0x1E,0,nullptr,nullptr,0,4}, {0x1F,0,nullptr,nullptr,0,4}, {0x20,0,nullptr,nullptr,0,4},
      {0x21,0,nullptr,nullptr,0,4}, {0x22,0,nullptr,nullptr,0,4}, {0x23,0,nullptr,nullptr,0,4}, {0x24,0,nullptr,nullptr,0,4},
      {0x25,0,nullptr,nullptr,0,4}, {0x26,0,nullptr,nullptr,0,4}, {0x27,0,nullptr,nullptr,0,4}, {0x28,0,nullptr,nullptr,0,4},
      {0x1C,0,"Enter",nullptr,0,9} },
    { {0x2A,0,"Shift",nullptr,S_SHIFT,9}, {0x2C,0,nullptr,nullptr,0,4}, {0x2D,0,nullptr,nullptr,0,4}, {0x2E,0,nullptr,nullptr,0,4},
      {0x2F,0,nullptr,nullptr,0,4}, {0x30,0,nullptr,nullptr,0,4}, {0x31,0,nullptr,nullptr,0,4}, {0x32,0,nullptr,nullptr,0,4},
      {0x33,0,nullptr,nullptr,0,4}, {0x34,0,nullptr,nullptr,0,4}, {0x35,0,nullptr,nullptr,0,4}, {0x48,1,nullptr,"chevron-up",0,4},
      {0x36,0,"Shift",nullptr,S_SHIFT,7} },
    { {0x1D,0,"Ctrl",nullptr,S_CTRL,6}, {0x5B,1,nullptr,"layout-grid",S_WIN,5}, {0x38,0,"Alt",nullptr,S_ALT,5},
      {0,0,nullptr,"languages",S_LANG,5}, {0x39,0,"",nullptr,0,17}, {0x01,0,"Esc",nullptr,0,5},
      {0x4B,1,nullptr,"chevron-left",0,4}, {0x50,1,nullptr,"chevron-down",0,4}, {0x4D,1,nullptr,"chevron-right",0,4},
      {0,0,nullptr,"keyboard",S_HIDE,5} },
};
constexpr int UNITS_PER_ROW = 60;   // ширина самого длинного ряда в четвертях клавиши
constexpr int GAP = 6, PAD = 10, KEY_H = 56;
constexpr u8 SHIFT_CODE = 0x2A, CTRL_CODE = 0x1D, ALT_CODE = 0x38, WIN_CODE = 0x5B;

void utf8(u32 cp, char* out) {
    int k = 0;
    if (cp < 0x80) out[k++] = (char)cp;
    else if (cp < 0x800) { out[k++] = (char)(0xC0 | (cp >> 6)); out[k++] = (char)(0x80 | (cp & 0x3F)); }
    else { out[k++] = (char)(0xE0 | (cp >> 12)); out[k++] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[k++] = (char)(0x80 | (cp & 0x3F)); }
    out[k] = 0;
}

class Osk : public Window {
public:
    bool shift = false, ctrl = false, alt = false, win = false;
    int pressR = -1, pressK = -1;

    Osk() : Window("Экранная клавиатура", 900, ROWS * KEY_H + (ROWS - 1) * GAP + 2 * PAD,
                   WF_TOPMOST | WF_ABOVEALL | WF_NOFOCUS | WF_NOSHADOW) {
        snprintIcon();
        dock();
    }

    void snprintIcon() { const char* s = "app-settings"; int i = 0; for (; s[i] && i < 31; ++i) icon[i] = s[i]; icon[i] = 0; }

    // Во всю ширину рабочей области монитора под курсором, у нижнего края.
    void dock() {
        Rect wa = wm::pointerArea();
        int w = imin(wa.w, 1400), h = frame.h;
        setFrame(Rect(wa.x + (wa.w - w) / 2, wa.bottom() - h, w, h));
    }

    Rect keyRect(int r, int k) const {
        int unit = (frame.w - 2 * PAD) * 1000 / UNITS_PER_ROW;
        int x = PAD;
        for (int i = 0; i < k; ++i) x += LAYOUT[r][i].width * unit / 1000;
        int w = LAYOUT[r][k].width * unit / 1000 - GAP;
        return Rect(x, PAD + r * (KEY_H + GAP), w, KEY_H);
    }

    bool latched(const Key& key) const {
        switch (key.special) {
            case S_SHIFT: return shift;
            case S_CTRL: return ctrl;
            case S_ALT: return alt;
            case S_WIN: return win;
            default: return key.code == 0x3A && keyboard::capsOn();
        }
    }

    void paint(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fill(Rect(0, 0, frame.w, frame.h), t.window);
        p.fill(Rect(0, 0, frame.w, 2), t.ink);
        for (int r = 0; r < ROWS; ++r)
            for (int k = 0; k < MAX_KEYS && LAYOUT[r][k].width; ++k) {
                const Key& key = LAYOUT[r][k];
                Rect kr = keyRect(r, k);
                bool on = latched(key), down = r == pressR && k == pressK;
                Color bg = down ? t.accent : on ? t.accentSoft : t.card;
                p.fillRound(kr, 8, bg);
                p.strokeRound(kr, 8, 2, t.ink);
                Color fg = down ? t.onAccent : t.text;
                if (key.icon) { p.iconCentered(key.icon, 22, kr, fg); continue; }
                char lbl[16];
                if (key.label) {
                    int i = 0; for (; key.label[i] && i < 15; ++i) lbl[i] = key.label[i]; lbl[i] = 0;
                } else {
                    u32 cp = keyboard::labelFor(key.code, shift);
                    if (!cp) continue;
                    utf8(cp, lbl);
                }
                p.textIn(kr, lbl, key.label ? F.body : F.sub, fg, AL_CENTER | AL_VCENTER);
            }
    }

    void press(const Key& key) {
        switch (key.special) {
            case S_SHIFT: shift = !shift; return;
            case S_CTRL: ctrl = !ctrl; return;
            case S_ALT: alt = !alt; return;
            case S_WIN: win = !win; return;
            case S_LANG: keyboard::toggleLayout(); return;
            case S_HIDE: wm::minimize(this); return;
            default: break;
        }
        // Залипшие модификаторы держатся ровно на одну клавишу.
        struct Mod { bool on; u8 code; bool ext; };
        const Mod mods[] = { { shift, SHIFT_CODE, false }, { ctrl, CTRL_CODE, false }, { alt, ALT_CODE, false }, { win, WIN_CODE, true } };
        for (const Mod& m : mods) if (m.on) keyboard::injectScancode(m.code, false, m.ext);
        keyboard::injectScancode(key.code, false, key.ext);
        keyboard::injectScancode(key.code, true, key.ext);
        for (const Mod& m : mods) if (m.on) keyboard::injectScancode(m.code, true, m.ext);
        shift = ctrl = alt = win = false;
    }

    void onMouse(const MouseEvent& e) override {
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
            for (int r = 0; r < ROWS; ++r)
                for (int k = 0; k < MAX_KEYS && LAYOUT[r][k].width; ++k)
                    if (keyRect(r, k).contains(e.x, e.y)) { pressR = r; pressK = k; press(LAYOUT[r][k]); invalidate(); return; }
        } else if (e.type == MOUSE_UP && pressR >= 0) {
            pressR = pressK = -1;
            invalidate();
        }
    }

    void onResize() override { invalidate(); }
};

Osk* g_osk = nullptr;
}

// Показать, если спрятана или закрыта. В отличие от launchOsk не убирает уже открытую.
void oskShow() {
    for (int i = 0; i < wm::count(); ++i)
        if (wm::at(i) == g_osk && !g_osk->dead) {
            if (g_osk->minimized) { g_osk->dock(); wm::restore(g_osk); }
            wm::raise(g_osk);
            return;
        }
    g_osk = new Osk();
    wm::add(g_osk, false);
}

Window* launchOsk(const char* arg) {
    (void)arg;
    for (int i = 0; i < wm::count(); ++i)
        if (wm::at(i) == g_osk && !g_osk->dead) {
            if (g_osk->minimized) { g_osk->dock(); wm::restore(g_osk); }
            else wm::minimize(g_osk);
            return g_osk;
        }
    g_osk = new Osk();
    wm::add(g_osk, false);
    return g_osk;
}
}
