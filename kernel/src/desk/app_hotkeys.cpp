// ЫвакОС - окно "Сочетания клавиш": у каждого действия из hotkeys.cpp своё сочетание.
// "Изменить" ждёт следующего нажатия и записывает его в keys.<действие>; если оно
// уже занято другим действием, спрашиваю и снимаю его там.
#include "../ui/locale.hpp"
#include "applist.hpp"
#include "hotkeys.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
using namespace hotkeys;

constexpr int ROW_H = 52, TOP = 86, FOOT = 64;

void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { s = ui::locale::part(s); int n = (int)strlen(d); scopy(d + n, s, cap - n); }

void cfgKey(const char* id, char* out) {
    int k = 0;
    for (const char* c = "keys."; *c; ++c) out[k++] = *c;
    for (const char* c = id; *c && k < 46; ++c) out[k++] = *c;
    out[k] = 0;
}

int combosOf(int action, Combo* out) {
    char ck[48]; cfgKey(actionAt(action).id, ck);
    int n = parseList(cfg(ck, actionAt(action).defaults), out);
    return n < 0 ? 0 : n;
}

void setCombos(int action, const Combo* c, int n) {
    char ck[48]; cfgKey(actionAt(action).id, ck);
    char v[160];
    formatList(c, n, v, sizeof v);
    setCfg(ck, n ? v : "-");
}

bool sameCombo(const Combo& a, const Combo& b) { return a.key == b.key && a.mods == b.mods; }

bool isModifier(u16 k) {
    using namespace keyboard;
    return k == K_SHIFT || k == K_CTRL || k == K_ALT || k == K_SUPER || k == K_CAPS;
}

class HotkeyEditor : public Form {
public:
    int scroll = 0, hover = -1, hoverBtn = -1;
    int capturing = -1;          // номер действия, для которого ждём нажатия
    Rect changeR[32], resetR[32], clearR[32], resetAllR;

    HotkeyEditor() : Form("Сочетания клавиш", 720, 640) {
        minW = 600; minH = 420;
    }
    ~HotkeyEditor() override { if (capturing >= 0) pauseHotkeys(false); }

    Rect listR() const { return Rect(16, TOP, clientW() - 32, clientH() - TOP - FOOT); }

    void startCapture(int i) {
        capturing = i;
        pauseHotkeys(true);
        invalidate();
    }
    void stopCapture() {
        capturing = -1;
        pauseHotkeys(false);
        invalidate();
    }

    void assign(int action, Combo c) {
        // Занято другим действием: спросить и снять там.
        for (int j = 0; j < actionCount(); ++j) {
            if (j == action) continue;
            Combo o[MAX_PER_ACTION]; int n = combosOf(j, o);
            for (int k = 0; k < n; ++k) {
                if (!sameCombo(o[k], c)) continue;
                char msg[200], name[48];
                format(c, name, sizeof name);
                scopy(msg, name, sizeof msg); scat(msg, " уже у действия \"", sizeof msg);
                scat(msg, actionAt(j).name, sizeof msg); scat(msg, "\". Отдать его сюда?", sizeof msg);
                HotkeyEditor* self = this;
                messageBox(this, "Сочетание занято", msg, "Отдать|Отмена", DLG_QUESTION, [self, action, c, j](int r) {
                    if (r != 0) return;
                    Combo oo[MAX_PER_ACTION]; int nn = combosOf(j, oo), m = 0;
                    for (int q = 0; q < nn; ++q) if (!sameCombo(oo[q], c)) oo[m++] = oo[q];
                    setCombos(j, oo, m);
                    self->put(action, c);
                });
                return;
            }
        }
        put(action, c);
    }

    // Новое сочетание становится первым, старые сдвигаются (больше трёх не держу).
    void put(int action, Combo c) {
        Combo o[MAX_PER_ACTION]; int n = combosOf(action, o);
        Combo r[MAX_PER_ACTION]; int m = 0;
        r[m++] = c;
        for (int k = 0; k < n && m < MAX_PER_ACTION; ++k) if (!sameCombo(o[k], c)) r[m++] = o[k];
        setCombos(action, r, m);
        invalidate();
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (capturing < 0 || !e.down) return false;
        using namespace keyboard;
        if (isModifier(e.key)) return true;
        int a = capturing;
        if (e.key == K_ESC && !e.mods) { stopCapture(); return true; }
        if (e.key == K_BACKSPACE && !e.mods) { stopCapture(); setCombos(a, nullptr, 0); return true; }
        Combo c;
        c.key = e.key >= 'A' && e.key <= 'Z' ? (u16)(e.key + 32) : e.key;
        c.mods = e.mods & (M_CTRL | M_ALT | M_SHIFT | M_SUPER);
        // Проверка через запись и разбор: так в настройки попадёт только то, что потом прочитается.
        char txt[48]; format(c, txt, sizeof txt);
        Combo back;
        stopCapture();
        if (!parse(txt, back)) { notify("Сочетания клавиш", "Эту клавишу назначить нельзя.", "keyboard", N_WARN); return true; }
        assign(a, back);
        return true;
    }

    void onEscape() override { if (capturing >= 0) stopCapture(); else destroy(); }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.text(20, 16, "Сочетания клавиш", F.header, t.text);
        p.text(20, 56, "Win, Alt+Tab, Alt+F4, Win+стрелки и Win+1..9 закреплены за окнами.", F.small, t.textDim);
        Rect L = listR();
        Painter::State st = p.save();
        p.clipRect(L);
        for (int i = 0; i < actionCount() && i < 32; ++i) {
            Rect r(L.x, L.y + i * ROW_H - scroll, L.w, ROW_H - 4);
            changeR[i] = resetR[i] = clearR[i] = Rect();
            if (r.bottom() < L.y || r.y > L.bottom()) continue;
            bool cap = capturing == i;
            p.fillRound(r, RADIUS_S, cap ? t.selected : hover == i ? t.hover : t.card);
            p.strokeRound(r, RADIUS_S, cap ? 2.f : 1.f, cap ? t.accent : t.border);
            p.textIn(Rect(r.x + 14, r.y, 230, r.h), actionAt(i).name, F.bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            char txt[160];
            if (cap) scopy(txt, "нажмите сочетание (Esc отмена, Backspace убрать)", sizeof txt);
            else { Combo c[MAX_PER_ACTION]; int n = combosOf(i, c); if (n) formatList(c, n, txt, sizeof txt); else scopy(txt, "нет", sizeof txt); }
            p.textIn(Rect(r.x + 250, r.y, r.w - 250 - 150, r.h), txt, cap ? F.small : F.bold, cap ? t.accent : t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            changeR[i] = Rect(r.right() - 142, r.y + 8, 32, 32);
            resetR[i] = Rect(r.right() - 102, r.y + 8, 32, 32);
            clearR[i] = Rect(r.right() - 62, r.y + 8, 32, 32);
            const char* icons[3] = { "pencil", "rotate-ccw", "x" };
            Rect* rs[3] = { &changeR[i], &resetR[i], &clearR[i] };
            for (int b = 0; b < 3; ++b) {
                if (hoverBtn == i * 3 + b) p.fillRound(*rs[b], RADIUS_S, t.hover);
                p.iconCentered(icons[b], 16, *rs[b], t.text);
            }
        }
        p.restore(st);
        resetAllR = Rect(clientW() - 236, clientH() - FOOT + 12, 220, 40);
        p.fillRound(resetAllR, RADIUS_S, hoverBtn == 1000 ? t.hover : t.window);
        p.strokeRound(resetAllR, RADIUS_S, 2, t.ink);
        p.textIn(resetAllR, "Всё по умолчанию", F.bold, t.text, AL_CENTER | AL_VCENTER);
        p.text(20, clientH() - FOOT + 22, "Карандаш - изменить, стрелка - по умолчанию, крестик - убрать.", F.small, t.textDim);
    }

    int btnAt(int x, int y) const {
        if (resetAllR.contains(x, y)) return 1000;
        for (int i = 0; i < actionCount() && i < 32; ++i) {
            if (changeR[i].contains(x, y)) return i * 3;
            if (resetR[i].contains(x, y)) return i * 3 + 1;
            if (clearR[i].contains(x, y)) return i * 3 + 2;
        }
        return -1;
    }
    int rowAt(int x, int y) const {
        Rect L = listR();
        if (!L.contains(x, y)) return -1;
        int i = (y - L.y + scroll) / ROW_H;
        return i < actionCount() ? i : -1;
    }

    void onMouseContent(const MouseEvent& e) override {
        if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) {
            int h = e.type == MOUSE_LEAVE ? -1 : rowAt(e.x, e.y), b = e.type == MOUSE_LEAVE ? -1 : btnAt(e.x, e.y);
            if (h != hover || b != hoverBtn) { hover = h; hoverBtn = b; invalidate(); }
        } else if (e.type == MOUSE_WHEEL) {
            int maxS = imax(0, actionCount() * ROW_H - listR().h);
            scroll = iclamp(scroll - e.wheel * ROW_H, 0, maxS);
            invalidate();
        } else if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
            int b = btnAt(e.x, e.y);
            if (b == 1000) {
                HotkeyEditor* self = this;
                messageBox(this, "Сочетания клавиш", "Вернуть все сочетания по умолчанию?", "Вернуть|Отмена", DLG_QUESTION, [self](int r) {
                    if (r != 0) return;
                    for (int i = 0; i < actionCount(); ++i) { char ck[48]; cfgKey(actionAt(i).id, ck); setCfg(ck, actionAt(i).defaults); }
                    self->invalidate();
                });
                return;
            }
            if (b >= 0) {
                int i = b / 3;
                char ck[48]; cfgKey(actionAt(i).id, ck);
                if (b % 3 == 0) startCapture(i);
                else if (b % 3 == 1) { setCfg(ck, actionAt(i).defaults); invalidate(); }
                else setCombos(i, nullptr, 0), invalidate();
                return;
            }
            int r = rowAt(e.x, e.y);
            if (r >= 0 && e.clicks == 2) startCapture(r);
        }
    }
};

HotkeyEditor* g_editor = nullptr;
bool alive(Window* w) {
    for (int i = 0; i < wm::count(); ++i) if (wm::at(i) == w && !w->dead) return true;
    return false;
}
}

Window* openHotkeyEditor() {
    if (alive(g_editor)) { wm::focus(g_editor); return g_editor; }
    g_editor = new HotkeyEditor();
    g_editor->centerOn(nullptr);
    wm::add(g_editor, true);
    return g_editor;
}
}
