// ЫвакОС - проверка аппаратных кнопок и сырых кодов клавиатуры.
// События приходят из драйвера до глобального обработчика mediaKey(), поэтому
// программа видит и правильные, и неизвестные E0-коды.
#include "applist.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/board.hpp"
#include "../power.hpp"

namespace yvak::desk {
namespace {
using namespace yvak::ui;
using namespace yvak::keyboard;

constexpr u32 C_INK = 0xFF1A1E29, C_DIM = 0xFF5E6475, C_RED = 0xFFE04A33,
              C_GREEN = 0xFF2F8A4E, C_YELLOW = 0xFFC98A12,
              C_PAPER = 0xFFFBF7EE, C_CARD = 0xFFEDE8DC;
constexpr int MAX_EVENTS = 18;

struct Str {
    char b[240];
    int n = 0;
    Str() { b[0] = 0; }
    Str& s(const char* t) { while (t && *t && n < (int)sizeof(b) - 1) b[n++] = *t++; b[n] = 0; return *this; }
    Str& x(u32 v, int digits) {
        const char* h = "0123456789abcdef";
        for (int k = digits - 1; k >= 0 && n < (int)sizeof(b) - 1; --k) b[n++] = h[(v >> (k * 4)) & 15];
        b[n] = 0;
        return *this;
    }
    Str& d(u32 v) {
        char t[16]; int k = 0;
        do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v && k < (int)sizeof(t));
        while (k && n < (int)sizeof(b) - 1) b[n++] = t[--k];
        b[n] = 0;
        return *this;
    }
};

struct Wanted {
    const char* label;
    u8 code;
    u16 key;
    bool seen = false;
};

const char* keyName(u16 key) {
    switch (key) {
        case K_VOLUP: return "громче (K_VOLUP)";
        case K_VOLDOWN: return "тише (K_VOLDOWN)";
        case K_CALC: return "калькулятор (K_CALC)";
        case K_MUTE: return "без звука (K_MUTE)";
        case K_PLAY: return "воспроизведение (K_PLAY)";
        case K_STOPMEDIA: return "стоп (K_STOPMEDIA)";
        case K_PREV: return "предыдущий (K_PREV)";
        case K_NEXT: return "следующий (K_NEXT)";
        case K_ESC: return "Escape";
        case K_ENTER: return "Enter";
        case K_UP: return "вверх";
        case K_DOWN: return "вниз";
        case K_LEFT: return "влево";
        case K_RIGHT: return "вправо";
        case K_NONE: return "неизвестный код";
        default: return "обычная клавиша";
    }
}

class KeyDiag : public Window {
    Wanted wanted_[3] = {
        { "Тише", 0x2E, K_VOLDOWN },
        { "Громче", 0x30, K_VOLUP },
        { "Калькулятор", 0x21, K_CALC },
    };
    DebugEvent events_[MAX_EVENTS] = {};
    int nEvents_ = 0;
    int total_ = 0;
    power::SciEvent sci_[12] = {};
    int nSci_ = 0;
    int totalSci_ = 0;

    void add(DebugEvent e) {
        if (nEvents_ < MAX_EVENTS) events_[nEvents_++] = e;
        else {
            for (int i = 1; i < MAX_EVENTS; ++i) events_[i - 1] = events_[i];
            events_[MAX_EVENTS - 1] = e;
        }
        ++total_;
        if ((e.flags & 3) == 1) {
            for (auto& w : wanted_) if (e.code == w.code && e.key == w.key) w.seen = true;
        }
    }

    Rect wantedRect(int i) const {
        int gap = 12, w = (clientW() - 48 - gap * 2) / 3;
        return Rect(16 + i * (w + gap), 130, w, 82);
    }

    void line(Painter& p, int y, const char* s, const Face* f, u32 c) {
        p.textIn(Rect(24, y, clientW() - 48, 24), s, f, c, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

public:
    KeyDiag() : Window("Проверка клавиш", 1100, 700, WF_NORMAL) {
        setIcon("app-settings");
        keyboard::clearDebugEvents();
        setTimer(50);
    }

    void paint(Painter& p) override {
        const Fonts& F = fonts();
        int W = clientW(), H = clientH();
        p.fill(Rect(0, 0, W, H), C_PAPER);
        p.textIn(Rect(24, 18, W - 48, 34), "Проверка аппаратных кнопок Dell", F.title, C_INK, AL_LEFT | AL_VCENTER);
        p.textIn(Rect(24, 54, W - 48, 24), "Нажмите каждую кнопку один раз. Зелёная карточка означает: получен ожидаемый E0-код.", F.small, C_DIM, AL_LEFT | AL_VCENTER);

        Str acpi;
        acpi.s("PS/2 ждёт E02E/E030/E021  |  Dell WMI/ACPI: ");
        if (!power::acpiReady()) acpi.s("нет");
        else {
            acpi.s("готов, SCI IRQ 0x").x(power::sciIrq(), 2);
            acpi.s(totalSci_ ? "  - принято событий: " : "  - событий пока нет");
            if (totalSci_) acpi.x((u32)totalSci_, 2);
        }
        p.textIn(Rect(24, 82, W - 48, 22), acpi.b, F.mono, totalSci_ ? C_GREEN : C_DIM, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);

        Str b2;
        b2.s("SMBIOS B2: ");
        if (!board::hasHotkeyTable()) b2.s("таблица Dell не найдена");
        else {
            b2.s("найдена, записей: ").d(board::hotkeyCount()).s("  ");
            int shown = 0;
            for (int i = 0; i < board::hotkeyCount() && shown < 5; ++i) {
                const auto* h = board::hotkeyAt(i);
                if (!h) continue;
                b2.s("E").x(h->scancode, 2).s("=").x(h->keycode, 4).s(" ");
                ++shown;
            }
        }
        p.textIn(Rect(24, 104, W - 48, 22), b2.b, F.mono, C_DIM, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);

        for (int i = 0; i < 3; ++i) {
            const Wanted& w = wanted_[i];
            Rect r = wantedRect(i);
            p.fillRound(r, 10, w.seen ? C_GREEN : C_CARD);
            Str a;
            a.s(w.label).s("  E0 ").x(w.code, 2);
            p.textIn(Rect(r.x + 12, r.y + 10, r.w - 24, 24), a.b, F.bodySemi, w.seen ? 0xFFFFFFFF : C_INK, AL_LEFT | AL_VCENTER);
            p.textIn(Rect(r.x + 12, r.y + 38, r.w - 24, 22), w.seen ? "ПРИНЯТО" : "Ожидается", F.small, w.seen ? 0xFFFFFFFF : C_YELLOW, AL_LEFT | AL_VCENTER);
        }

        p.textIn(Rect(24, 238, W - 48, 26), "Последние события драйвера и ACPI", F.bodySemi, C_INK, AL_LEFT | AL_VCENTER);
        p.fillRound(Rect(16, 272, W - 32, H - 320), 10, C_CARD);
        if (!nEvents_) {
            p.textIn(Rect(32, 296, W - 64, 28), "Событий пока нет. Нажмите тише, громче или калькулятор.", F.body, C_DIM, AL_LEFT | AL_VCENTER);
        } else {
            int y = 288;
            for (int i = nEvents_ - 1; i >= 0 && y < H - 112; --i) {
                const DebugEvent& e = events_[i];
                Str s;
                if (e.flags & 1) s.s("E0 "); else s.s("   ");
                s.x(e.code, 2).s((e.flags & 2) ? "  отпуск  ->  " : "  нажатие -> ").s(keyName(e.key));
                bool expected = false;
                if (!(e.flags & 2)) for (const auto& w : wanted_) if (e.code == w.code && e.key == w.key) expected = true;
                line(p, y, s.b, F.mono, expected ? C_GREEN : (e.key == K_NONE ? C_RED : C_INK));
                y += 25;
            }
        }

        if (totalSci_) {
            const power::SciEvent& e = sci_[nSci_ ? nSci_ - 1 : 0];
            Str s;
            if (e.ecQuery >= 0) s.s("Последнее событие EC: _Q").x((u32)e.ecQuery, 2).s("  (кнопка на корпусе шлёт его вместо кода клавиатуры)");
            else s.s("Последний ACPI: PM1=").x(e.pm1, 4).s(" GPE=").x((u32)e.gpe, 8);
            p.textIn(Rect(32, H - 90, W - 64, 22), s.b, F.mono, C_GREEN, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        } else {
            p.textIn(Rect(32, H - 90, W - 64, 22), "Событий ACPI и EC пока не было. Это нормально, если кнопки шлют обычные коды.", F.small, C_DIM, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }

        Str foot;
        foot.s("Всего событий: ");
        char num[24]; int k = total_, n = 0;
        do { num[n++] = (char)('0' + k % 10); k /= 10; } while (k);
        while (n) foot.b[foot.n++] = num[--n];
        foot.b[foot.n] = 0;
        foot.s("    C - очистить    Esc - закрыть");
        p.textIn(Rect(24, H - 38, W - 48, 24), foot.b, F.small, C_DIM, AL_LEFT | AL_VCENTER);
    }

    void onTimer() override {
        DebugEvent e;
        bool changed = false;
        while (keyboard::pollDebugEvent(e)) { add(e); changed = true; }
        power::SciEvent s;
        while (power::pollSciEvent(s)) {
            if (nSci_ < (int)(sizeof(sci_) / sizeof(sci_[0]))) sci_[nSci_++] = s;
            else {
                for (int i = 1; i < nSci_; ++i) sci_[i - 1] = sci_[i];
                sci_[nSci_ - 1] = s;
            }
            ++totalSci_;
            changed = true;
        }
        if (changed) invalidate();
    }

    bool onKey(const KeyEvent& e) override {
        if (!e.down) return false;
        if (e.key == K_ESC) { close(); return true; }
        if (e.key == 'c' || e.key == 'C') {
            nEvents_ = total_ = totalSci_ = nSci_ = 0;
            for (auto& w : wanted_) w.seen = false;
            keyboard::clearDebugEvents();
            invalidate();
            return true;
        }
        return false;
    }
};
}

Window* launchKeyDiag(const char*) {
    KeyDiag* w = new KeyDiag();
    w->centerOn(nullptr);
    wm::add(w, true);
    wm::toggleMaximize(w);
    return w;
}
}
