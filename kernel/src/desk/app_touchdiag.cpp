// ЫвакОС - проверка сенсора прямо на панели: что нашлось на USB (хабы, устройства,
// принят ли режим multitouch), сколько пришло отчётов и касаний, и поле, где видно
// каждое касание отдельно. Кнопкой отчёт пишется на флешку сразу, без ожидания.
#include "applist.hpp"
#include "panel.hpp"
#include "../drivers/touch.hpp"
#include "../drivers/xhci.hpp"
#include "../drivers/keyboard.hpp"

namespace yvak::desk {
namespace {
using namespace yvak::ui;

// Строка без snprintf: в ядре его нет.
struct Str {
    char b[200];
    int n = 0;
    Str() { b[0] = 0; }
    Str& s(const char* t) { while (t && *t && n < 199) b[n++] = *t++; b[n] = 0; return *this; }
    Str& u(u64 v) {
        char t[24]; int k = 0;
        do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (k && n < 199) b[n++] = t[--k];
        b[n] = 0;
        return *this;
    }
    Str& x(u32 v, int digits) {
        const char* h = "0123456789abcdef";
        for (int k = digits - 1; k >= 0 && n < 199; --k) b[n++] = h[(v >> (k * 4)) & 15];
        b[n] = 0;
        return *this;
    }
};

constexpr int MAX_LIVE = 20;
constexpr u32 C_INK = 0xFF1A1E29, C_DIM = 0xFF5E6475, C_RED = 0xFFE04A33, C_GREEN = 0xFF2F8A4E,
              C_YELLOW = 0xFFC98A12, C_PAPER = 0xFFFBF7EE, C_CARD = 0xFFEDE8DC;
const u32 DOT[6] = { 0xFFE04A33, 0xFF2D6CDF, 0xFF2F8A4E, 0xFF8A4FD1, 0xFFC98A12, 0xFF1A1E29 };

struct Live { u32 key; int x, y; u16 rx, ry; bool on; };

class TouchDiag : public Window {
public:
    Live live[MAX_LIVE] = {};
    u32 contacts = 0, ups = 0;
    int maxTogether = 0;
    int ticks = 0;
    char msg[120] = "";

    TouchDiag() : Window("Проверка сенсора", 1200, 800, WF_NORMAL) {
        setIcon("mouse-pointer-2");
        touch::wantContacts();
        wm::setTouchGrab(this);
        setTimer(30);
    }
    ~TouchDiag() override { if (wm::touchGrab() == this) wm::setTouchGrab(nullptr); }

    int nLive() const { int k = 0; for (auto& l : live) k += l.on; return k; }

    Rect btn(int i) {
        int W = clientW(), H = clientH();
        int bw = (W - 48 - 2 * 16) / 3;
        return Rect(24 + i * (bw + 16), H - 88, bw, 64);
    }
    Rect area() { int W = clientW(), H = clientH(); return Rect(W / 2 + 12, 100, W / 2 - 36, H - 100 - 108); }

    // Статус одной строкой и её цвет: главное, что надо понять с первого взгляда.
    void status(Str& t, u32& c) {
        int touchDev = -1;
        for (int i = 0; i < xhci::devices(); ++i) if (xhci::deviceType(i) == 3 && !xhci::devSecondary(i)) { touchDev = i; break; }
        if (touchDev < 0 && !touch::present()) {
            t.s("Сенсор не найден. Устройств USB с вводом: ").u((u64)xhci::devices()).s(", хабов: ").u((u64)xhci::hubCount());
            c = C_RED;
            return;
        }
        if (touch::count() == 0 && contacts == 0) {
            t.s("Сенсор найден, касаний пока не было. Коснитесь экрана");
            if (touchDev >= 0 && xhci::devMode(touchDev) == 2) t.s(" (режим multitouch не принят)");
            c = C_YELLOW;
            return;
        }
        t.s("Сенсор работает: событий ").u(touch::count()).s(", касаний ").u(contacts).s(", пальцев сразу до ").u((u64)maxTogether);
        c = C_GREEN;
    }

    void line(Painter& p, int& y, const char* s, const Face* f, u32 c) {
        p.textIn(Rect(24, y, clientW() / 2 - 36, 22), s, f, c, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        y += 24;
    }

    void paintInfo(Painter& p, int y) {
        const Fonts& F = fonts();
        line(p, y, "Хабы", F.bodySemi, C_INK);
        if (!xhci::hubCount()) line(p, y, "  нет", F.small, C_DIM);
        for (int k = 0; k < xhci::hubCount(); ++k) {
            u16 v = 0, pi = 0, lv = 0; int rp = 0, tier = 0, np = 0; u32 rt = 0;
            if (!xhci::hubInfo(k, v, pi, rp, rt, tier, np, lv)) continue;
            Str t;
            t.s("  ").x(v, 4).s(":").x(pi, 4).s("  корень ").u((u64)rp).s(", уровень ").u((u64)tier).s(", портов ").u((u64)np).s(", заняты:");
            bool any = false;
            for (int q = 1; q <= np; ++q) if (lv & (1u << q)) { t.s(" ").u((u64)q); any = true; }
            if (!any) t.s(" нет");
            line(p, y, t.b, F.small, C_INK);
        }
        y += 8;
        line(p, y, "Устройства ввода USB", F.bodySemi, C_INK);
        if (!xhci::devices()) line(p, y, "  нет", F.small, C_DIM);
        for (int k = 0; k < xhci::devices() && y < clientH() - 200; ++k) {
            int ty = xhci::deviceType(k);
            u16 v = 0, pi = 0; u32 rt = 0;
            xhci::devVidPid(k, v, pi);
            int rp = xhci::devRootPort(k, rt);
            Str t;
            t.s("  ").s(ty == 1 ? "клавиатура" : ty == 2 ? "мышь" : ty == 3 ? "сенсор" : "?").s(" ").x(v, 4).s(":").x(pi, 4);
            t.s(", ифс ").u((u64)(xhci::devIfNum(k) < 0 ? 0 : xhci::devIfNum(k)));
            if (xhci::devSecondary(k)) t.s(" доп.");
            t.s(", порт ").u((u64)rp);
            if (rt) t.s(" через хаб");
            t.s(", отчётов ").u((u64)xhci::devReports(k));
            u32 c = xhci::devReports(k) ? C_INK : C_DIM;
            line(p, y, t.b, F.small, c);
            int fingers = 0, pens = 0, rid = 0; bool absP = false;
            if (xhci::devTouchInfo(k, fingers, pens, rid, absP)) {
                Str d;
                if (absP) d.s("      абсолютный указатель");
                else d.s("      пальцев ").u((u64)fingers).s(", перьев ").u((u64)pens).s(", отчёт ").u((u64)rid);
                int m = xhci::devMode(k);
                if (m == 1) d.s(", multitouch включён");
                if (m == 2) d.s(", multitouch НЕ принят");
                line(p, y, d.b, F.small, m == 2 ? C_RED : C_DIM);
                int rl = xhci::devReportLen(k);
                if (xhci::devReports(k) && rl > 0) {
                    Str h;
                    h.s("      ");
                    for (int j = 0; j < rl && j < 24; ++j) h.x((u32)xhci::devReportByte(k, j), 2).s(" ");
                    line(p, y, h.b, F.mono, C_DIM);
                }
            }
        }
    }

    void paint(Painter& p) override {
        const Fonts& F = fonts();
        int W = clientW(), H = clientH();
        p.fill(Rect(0, 0, W, H), C_PAPER);
        Str st; u32 sc = C_INK;
        status(st, sc);
        p.fillRound(Rect(16, 16, W - 32, 64), 12, sc);
        p.textIn(Rect(36, 16, W - 72, 64), st.b, F.sub, 0xFFFFFFFF, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);

        paintInfo(p, 100);

        Rect a = area();
        p.fillRound(a, 14, C_CARD);
        if (!nLive()) p.textIn(a, "Коснитесь здесь одним или несколькими пальцами, стилусом", F.body, C_DIM, AL_CENTER | AL_VCENTER);
        Str cnt;
        cnt.s("Сейчас на экране: ").u((u64)nLive()).s(", всего касаний ").u(contacts);
        p.textIn(Rect(a.x + 16, a.y + 8, a.w - 32, 24), cnt.b, F.small, C_DIM, AL_LEFT | AL_VCENTER);

        // Касания рисуем там, где они на самом деле, хоть и вне поля: так видна калибровка.
        for (int i = 0; i < MAX_LIVE; ++i) {
            const Live& l = live[i];
            if (!l.on) continue;
            u32 c = DOT[(l.key & 0xFF) % 6];
            p.strokeCircle((float)l.x, (float)l.y, 28, 4, c);
            p.fill(Rect(l.x - 40, l.y, 80, 1), c);
            p.fill(Rect(l.x, l.y - 40, 1, 80), c);
            Str t;
            u32 id = l.key & 0xFF;
            if (id >= 0xF0) t.s("перо ").u(id - 0xF0 + 1);
            else if (id == 0xE8) t.s("мышь сенсора");
            else if (id >= 0xD0 && id < 0xE0) t.s("палец (отчёт на 1)");
            else t.s("палец ").u(id);
            t.s("  ").u(l.rx).s(",").u(l.ry);
            p.textIn(Rect(l.x + 34, l.y - 34, 300, 22), t.b, F.small, c, AL_LEFT | AL_VCENTER);
        }

        static const char* L[3] = { "Сохранить отчёт на флешку (S)", "Калибровка (K)", "Закрыть (Esc)" };
        for (int i = 0; i < 3; ++i) {
            Rect b = btn(i);
            p.fillRound(b, 12, i == 0 ? C_RED : C_CARD);
            p.textIn(b, L[i], F.bodySemi, i == 0 ? 0xFFFFFFFF : C_INK, AL_CENTER | AL_VCENTER);
        }
        if (msg[0]) p.textIn(Rect(24, H - 120, W - 48, 24), msg, F.small, C_INK, AL_LEFT | AL_VCENTER);
    }

    void setMsg(const char* s) { int k = 0; while (s[k] && k < 119) { msg[k] = s[k]; ++k; } msg[k] = 0; }

    void press(int cx, int cy) {
        for (int i = 0; i < 3; ++i) if (btn(i).contains(cx, cy)) { act(i); return; }
    }

    void act(int i) {
        {
            if (i == 0) {
                setMsg(bootReportNow() ? "Отчёт записан на флешку: YVAK-BOOT-<плата>.txt и YVAK-BOOT.txt"
                                       : "Не записалось: флешка с системой не найдена или занята");
            } else if (i == 1) {
                if (launchTouchCal) launchTouchCal(nullptr);
            } else close();
            invalidate();
        }
    }

    Live* find(u32 key) {
        for (auto& l : live) if (l.on && l.key == key) return &l;
        return nullptr;
    }

    void onTimer() override {
        touch::Contact c;
        bool changed = false;
        Rect cr = clientRect();
        while (touch::pollContact(c)) {
            u32 key = ((u32)c.dev << 8) | c.id;
            u16 x = c.x, y = c.y;
            touch::apply(x, y);
            int px = (int)((i64)x * (wm::screenW() - 1) / 65535) - cr.x;
            int py = (int)((i64)y * (wm::screenH() - 1) / 65535) - cr.y;
            Live* l = find(key);
            if (c.down) {
                if (!l) {
                    for (auto& f : live) if (!f.on) { l = &f; break; }
                    if (!l) continue;
                    *l = Live{ key, px, py, c.x, c.y, true };
                    ++contacts;
                    int n = nLive();
                    if (n > maxTogether) maxTogether = n;
                } else { l->x = px; l->y = py; l->rx = c.x; l->ry = c.y; }
            } else if (l) {
                l->on = false;
                ++ups;
                press(px, py);
            }
            changed = true;
        }
        if (++ticks >= 15) { ticks = 0; changed = true; }    // счётчики USB раз в полсекунды
        if (changed) invalidate();
    }

    // Если рамка шлёт только мышь (multitouch не включился), кнопки жмутся и так.
    void onMouse(const MouseEvent& e) override {
        if (e.type == MOUSE_UP && e.button == BTN_LEFT) press(e.x, e.y);
    }

    bool onKey(const KeyEvent& e) override {
        if (!e.down) return false;
        // Кнопки доступны и без мыши: на панели, где касание не работает, это единственный путь.
        if (e.key == keyboard::K_ESC) { close(); return true; }
        if (e.key == 's' || e.key == 'S' || e.key == '\n' || e.key == keyboard::K_ENTER) { act(0); return true; }
        if (e.key == 'k' || e.key == 'K') { act(1); return true; }
        return false;
    }
};
}

Window* launchTouchDiag(const char*) {
    TouchDiag* w = new TouchDiag();
    w->centerOn(nullptr);
    wm::add(w, true);
    wm::toggleMaximize(w);
    return w;
}
}
