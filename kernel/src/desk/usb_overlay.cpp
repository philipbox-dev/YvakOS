// ЫвакОС - сводка USB сама поверх экрана входа, для панели без клавиатуры.
//
// На Мостехе клавиатуру дают не всегда, а если сенсор не заработал, то дальше экрана входа
// не пройти и команду `usb` не набрать. Поэтому: если за 30 секунд после загрузки не было
// ни касания, ни клавиши, а машина похожа на панель (SMBIOS Мостех или виден
// сенсор CVT 1ff7), сводка выходит на весь экран сама. Её остаётся сфотографировать.
// Касание или клавиша убирают окно насовсем до перезагрузки.
#include "panel.hpp"
#include "../ui/wm.hpp"
#include "../ui/widgets.hpp"
#include "../ui/text.hpp"
#include "../drivers/touch.hpp"
#include "../drivers/xhci.hpp"
#include "../drivers/board.hpp"
#include "../lib/klog.hpp"

namespace yvak::desk {
namespace {
using namespace yvak::ui;

constexpr u64 WAIT_MS = 30000;
constexpr int REFRESH_MS = 2000;
constexpr u16 VID_CVT = 0x1ff7;
constexpr int TEXT_CAP = 20480;

class UsbOverlay : public Window {
public:
    char* text = nullptr;
    u64 openedInputMs = 0;

    UsbOverlay() : Window("Сводка USB", wm::screenW(), wm::screenH(),
                          WF_POPUP | WF_TOPMOST | WF_NOTASKBAR | WF_NOSHADOW | WF_NOFOCUS) {
        Rect a = wm::primaryArea();
        frame = a;
        radius = 0;
        text = new char[TEXT_CAP];
        text[0] = 0;
        refresh();
        setTimer(REFRESH_MS);
    }
    ~UsbOverlay() override { delete[] text; }

    void refresh() {
        int n = selfTestText(text, TEXT_CAP);
        if (n < TEXT_CAP - 2) { text[n++] = '\n'; text[n] = 0; }
        xhci::summary(text + n, TEXT_CAP - n);
        invalidate();
    }

    void onTimer() override {
        refresh();
        wm::raise(this);        // экран входа тоже наверху: не даём ему накрыть сводку
    }

    void paint(Painter& p) override {
        int W = clientW(), H = clientH();
        p.fill(Rect(0, 0, W, H), 0xFF10141C);
        const Fonts& F = fonts();
        p.textIn(Rect(32, 16, W - 64, 40), "Самопроверка и сводка USB. Сфотографируйте этот экран целиком.", F.sub, 0xFFFFD27A,
                 AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        Str hint;
        hint.s("Плата: ").s(board::name()).s(". Касаний: ").u(touch::downs()).s(", событий сенсора: ").u(touch::count())
            .s(". Окно уйдёт от касания или клавиши.");
        p.textIn(Rect(32, 56, W - 64, 26), hint.b, F.small, 0xFFB8C0D0, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        const Face* mono = F.mono;
        int lh = lineHeight(mono) + 2;
        int y = 96;
        const char* s = text;
        while (*s && y + lh < H) {
            const char* e = s;
            while (*e && *e != '\n') ++e;
            p.textIn(Rect(32, y, W - 64, lh), s, mono, 0xFFE8ECF4, AL_LEFT | AL_VCENTER | AL_ELLIPSIS, (int)(e - s));
            y += lh;
            s = *e ? e + 1 : e;
        }
    }

private:
    struct Str {
        char b[200]; int n = 0;
        Str() { b[0] = 0; }
        Str& s(const char* t) { while (t && *t && n < 199) b[n++] = *t++; b[n] = 0; return *this; }
        Str& u(u64 v) {
            char t[24]; int k = 0;
            do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
            while (k && n < 199) b[n++] = t[--k];
            b[n] = 0;
            return *this;
        }
    };
};

UsbOverlay* g_overlay = nullptr;

bool alive(Window* w) {
    if (!w) return false;
    for (int i = 0; i < wm::count(); ++i) if (wm::at(i) == w && !w->dead) return true;
    return false;
}

// Настоящий ввод: нажатие клавиши или касание. Движение мыши не считаю: сенсор и мышь
// панели могут слать пустые отчёты, окно не должно от них пропадать.
u32 inputMark() { return wm::keyPresses() + touch::downs(); }
}

void usbOverlayTick() {
    static u64 start = 0;
    static bool done = false;
    static u32 markAtOpen = 0;
    u64 now = wm::nowMs();
    if (!start) { start = now ? now : 1; return; }
    if (g_overlay) {
        // Ввод появился: окно больше не нужно. idleMs меряет время от последнего ввода.
        if (inputMark() != markAtOpen || !alive(g_overlay)) {
            if (alive(g_overlay)) g_overlay->close();
            g_overlay = nullptr;
        }
        return;
    }
    if (done || now - start < WAIT_MS) return;
    done = true;
    bool panelLike = board::mostech() || xhci::seenVendor(VID_CVT);
    bool noInput = inputMark() == 0;
    if (!panelLike || !noInput) return;
    klog::f("панель: 30 с без ввода, показываю сводку USB поверх экрана\n");
    markAtOpen = inputMark();
    g_overlay = new UsbOverlay();
    wm::add(g_overlay, false);
}
}
