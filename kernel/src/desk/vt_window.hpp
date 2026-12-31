// ЫвакОС - окно с эмулятором xterm (apps/vt): сырой ввод, цвета, курсор, второй экран, выделение
// мышью, прокрутка. Что за программа по ту сторону, решает наследник: Linux или SSH.
#pragma once
#include "applist.hpp"
#include "fileutil.hpp"
#include "ownfonts.hpp"
#include "../apps/vt.hpp"
#include "../drivers/keyboard.hpp"
#include "../lib/string.h"
#include "../ui/widgets.hpp"

namespace yvak::desk {
namespace vtw {
inline void vtCopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

constexpr u32 BG = 0x141923, FG = 0xEDE6D6;
constexpr int PAD = 8;
constexpr int PUMP_MS = 16;
constexpr int READ_PER_TICK = 256 * 1024;     // за тик забираем не больше: окно не должно вставать
constexpr int SYNC_MAX_TICKS = 12;            // синхронный вывод дольше 200 мс - рисуем всё равно

inline vt::Key mapKey(u16 k) {
    using namespace keyboard;
    switch (k) {
        case K_UP: return vt::K_UP;
        case K_DOWN: return vt::K_DOWN;
        case K_LEFT: return vt::K_LEFT;
        case K_RIGHT: return vt::K_RIGHT;
        case K_HOME: return vt::K_HOME;
        case K_END: return vt::K_END;
        case K_PGUP: return vt::K_PGUP;
        case K_PGDN: return vt::K_PGDN;
        case K_INSERT: return vt::K_INS;
        case K_DELETE: return vt::K_DEL;
        case K_ENTER: return vt::K_ENTER;
        case K_TAB: return vt::K_TAB;
        case K_BACKSPACE: return vt::K_BACKSPACE;
        case K_ESC: return vt::K_ESC;
        default:
            if (k >= K_F1 && k <= K_F12) return static_cast<vt::Key>(vt::K_F1 + (k - K_F1));
            return vt::K_NONE;
    }
}

inline u8 mapMods(u8 m) {
    u8 r = 0;
    if (m & keyboard::M_SHIFT) r |= vt::M_SHIFT;
    if (m & keyboard::M_ALT) r |= vt::M_ALT;
    if (m & keyboard::M_CTRL) r |= vt::M_CTRL;
    return r;
}

inline u32 mix(u32 a, u32 b, int pct) {
    auto ch = [&](int sh) { return (((a >> sh) & 0xFF) * (100 - pct) + ((b >> sh) & 0xFF) * pct) / 100; };
    return (ch(16) << 16) | (ch(8) << 8) | ch(0);
}

}  // namespace vtw

class VtWindow : public Window {
protected:
    // Программа по ту сторону: её вывод, ввод для неё, размер окна.
    virtual int  source(char* buf, int cap) = 0;           // 0 - пока ничего
    virtual void toProgram(const char* s, int n) = 0;
    virtual void programSize(int cols, int rows) = 0;
    virtual bool programAlive() = 0;
    virtual int  programEnd(char* note, int cap) = 0;      // забыть её; строка под конец вывода
    virtual void stop() = 0;

public:
    vt::Screen scr;
    bool exited = false;
    const Face* f = nullptr;
    const Face* fb = nullptr;
    int cw = 8, ch = 16;
    int scroll = 0;                 // строк истории над экраном
    u64 seenVer = 0;
    int syncTicks = 0;
    char seenTitle[128] = {};
    char baseTitle[64] = {};
    bool selecting = false;
    int selL0 = -1, selC0 = 0, selL1 = -1, selC1 = 0;   // строки в общей нумерации (история + экран)

    explicit VtWindow(const char* title) : Window(title, 980, 620) {
        solidBg = true;
        vtw::vtCopy(baseTitle, title, sizeof(baseTitle));
        int fam = fontChosen("term.family", MONO);
        f = font(14, REGULAR, fam);
        fb = font(14, BOLD, fam);
        cw = (advance64(f, 'M') + 32) >> 6;
        ch = lineHeight(f) + 2;
        minW = 360; minH = 200;
        setIcon("app-terminal");
    }

    Color background() const override { return rgb(vtw::BG); }

    int gridCols() const { return imax(20, (clientW() - 2 * vtw::PAD) / imax(1, cw)); }
    int gridRows() const { return imax(5, (clientH() - 2 * vtw::PAD) / imax(1, ch)); }

    bool openScreen() {
        if (!scr.init(gridCols(), gridRows())) return false;
        scr.setDefaultColors(vtw::FG, vtw::BG);
        setTimer(vtw::PUMP_MS);
        return true;
    }

    bool onCloseRequest() override { stop(); return true; }

    void onResize() override {
        if (scr.cols()) {
            scr.resize(gridCols(), gridRows());
            if (!exited) programSize(scr.cols(), scr.rows());
        }
        invalidate();
    }

    void send(const char* s, int n) { if (n > 0 && !exited) toProgram(s, n); }

    void pump() {
        if (exited) return;
        static char buf[8192];
        int total = 0;
        while (total < vtw::READ_PER_TICK) {
            int n = source(buf, sizeof(buf));
            if (n <= 0) break;
            scr.feed(buf, n);
            total += n;
        }
        char rep[256];
        for (int n; (n = scr.takeReply(rep, sizeof(rep))) > 0;) send(rep, n);
        static char clip[16 * 1024];
        int cl = scr.takeClipboard(clip, sizeof(clip));
        if (cl >= 0) {
            ui::clipboard::set(clip, cl);
            notify(baseTitle, "Скопировано в буфер обмена", "clipboard", N_INFO);
        }
        if (!programAlive() && total == 0) {
            exited = true;
            char note[200], msg[240] = "\r\n\x1b[2m[";
            programEnd(note, sizeof(note));
            int l = (int)strlen(msg);
            vtw::vtCopy(msg + l, note, (int)sizeof(msg) - l - 12);
            l = (int)strlen(msg);
            vtw::vtCopy(msg + l, "]\x1b[0m\r\n", (int)sizeof(msg) - l);
            scr.feed(msg, (int)strlen(msg));
        }
        if (strcmp(seenTitle, scr.title())) {
            vtw::vtCopy(seenTitle, scr.title(), sizeof(seenTitle));
            setTitle(seenTitle[0] ? seenTitle : baseTitle);
        }
    }

    void onTimer() override {
        pump();
        if (scr.version() == seenVer) return;
        // Программа собирает кадр (?2026): не рисуем полкадра, но и не ждём вечно.
        if (scr.synchronized() && ++syncTicks < vtw::SYNC_MAX_TICKS) return;
        syncTicks = 0;
        seenVer = scr.version();
        invalidate();
    }

    // ---- строки в общей нумерации: сначала история, потом экран ----
    int totalLines() const { return scr.historyCount() + scr.rows(); }
    int firstVisible() const { return imax(0, scr.historyCount() - scroll); }

    const vt::Cell* lineAt(int l, int& len) const {
        int h = scr.historyCount();
        if (l < h) return scr.historyRow(l, len);
        len = scr.cols();
        return scr.row(l - h);
    }

    Color resolve(u32 c, bool isFg) const {
        if (c == vt::COLOR_DEFAULT) return rgb(isFg ? vtw::FG : vtw::BG);
        if ((c & 0xFF000000) == vt::PAL) return rgb(vt::paletteRgb((int)(c & 0xFF)));
        return rgb(c & 0xFFFFFF);
    }

    bool selected(int l, int c) const {
        if (selL0 < 0) return false;
        int a0 = selL0, c0 = selC0, a1 = selL1, c1 = selC1;
        if (a1 < a0 || (a1 == a0 && c1 < c0)) { int t = a0; a0 = a1; a1 = t; t = c0; c0 = c1; c1 = t; }
        if (l < a0 || l > a1) return false;
        if (l == a0 && c < c0) return false;
        if (l == a1 && c >= c1) return false;
        return true;
    }

    void paint(Painter& p) override {
        Painter::State st = p.save();
        p.clipRect(Rect(0, 0, clientW(), clientH()));
        int rows = scr.rows(), first = firstVisible();
        int hist = scr.historyCount();
        for (int r = 0; r < rows; ++r) {
            int l = first + r;
            int len = 0;
            const vt::Cell* cells = lineAt(l, len);
            int y = vtw::PAD + r * ch;
            for (int x = 0; x < len && x < scr.cols(); ++x) {
                const vt::Cell& c = cells[x];
                if (c.attr & vt::A_WIDE_TAIL) continue;
                u32 fgv = c.fg, bgv = c.bg;
                Color fgc = resolve(fgv, true), bgc = resolve(bgv, false);
                if (c.attr & vt::A_INVERSE) { Color t = fgc; fgc = bgc; bgc = t; }
                bool cursorHere = scroll == 0 && l - hist == scr.cursorY() && x == scr.cursorX() && scr.cursorVisible();
                if (cursorHere && focused()) { Color t = fgc; fgc = bgc; bgc = t; }
                if (selected(l, x)) bgc = rgb(vtw::mix(bgc & 0xFFFFFF, 0x6A7AA0, 60));
                int w = (c.attr & vt::A_WIDE) ? 2 : 1;
                Rect cell(vtw::PAD + x * cw, y, cw * w, ch);
                if (bgc != rgb(vtw::BG) || cursorHere) p.fill(cell, bgc);
                if (cursorHere && !focused()) p.strokeRound(cell, 1, 1, rgb(vtw::FG));
                if (c.attr & vt::A_DIM) fgc = rgb(vtw::mix(fgc & 0xFFFFFF, bgc & 0xFFFFFF, 45));
                if ((c.attr & vt::A_HIDDEN) || c.cp == ' ' || !c.cp) continue;
                char u[4];
                int n = utf8Encode(c.cp, u);
                p.text(cell.x, y + 1, u, (c.attr & vt::A_BOLD) ? fb : f, fgc, n);
                if (c.attr & vt::A_UNDER) p.hline(cell.x, y + ch - 2, cell.w, fgc);
                if (c.attr & vt::A_STRIKE) p.hline(cell.x, y + ch / 2, cell.w, fgc);
            }
            // Курсор за концом короткой строки истории не нужен; на экране - пустая клетка.
            if (scroll == 0 && l - hist == scr.cursorY() && scr.cursorVisible() && scr.cursorX() >= len) {
                Rect cell(vtw::PAD + scr.cursorX() * cw, y, cw, ch);
                if (focused()) p.fill(cell, rgb(vtw::FG)); else p.strokeRound(cell, 1, 1, rgb(vtw::FG));
            }
        }
        p.restore(st);
        if (hist > 0 && scroll > 0) {
            int total = totalLines();
            int trackH = clientH() - 16;
            int th = imax(30, trackH * rows / imax(1, total));
            int ty = 8 + (trackH - th) * (hist - scroll) / imax(1, hist);
            p.fillRound(Rect(clientW() - 10, ty, 5, th), 2.5f, rgba(vtw::FG, 110));
        }
    }

    void scrollBy(int d) {
        scroll = iclamp(scroll + d, 0, scr.historyCount());
        invalidate();
    }

    void copySelection() {
        if (selL0 < 0) return;
        int a0 = selL0, c0 = selC0, a1 = selL1, c1 = selC1;
        if (a1 < a0 || (a1 == a0 && c1 < c0)) { int t = a0; a0 = a1; a1 = t; t = c0; c0 = c1; c1 = t; }
        constexpr int CAP = 256 * 1024;
        char* out = static_cast<char*>(allocBytes(CAP));
        if (!out) return;
        int k = 0;
        for (int l = a0; l <= a1 && k < CAP - 8 * vt::Screen::MAX_COLS; ++l) {
            int len; const vt::Cell* c = lineAt(l, len);
            int x0 = l == a0 ? c0 : 0, x1 = l == a1 ? imin(c1, len) : len;
            int lineStart = k;
            for (int i = x0; i < x1 && c; ++i) if (!(c[i].attr & vt::A_WIDE_TAIL)) k += utf8Encode(c[i].cp ? c[i].cp : ' ', out + k);
            while (k > lineStart && out[k - 1] == ' ') --k;
            if (l != a1) out[k++] = '\n';
        }
        ui::clipboard::set(out, k);
        freeBytes(out);
    }

    void paste() {
        const char* s = ui::clipboard::get();
        int n = ui::clipboard::length();
        if (!s || n <= 0) return;
        if (scr.bracketedPaste()) send("\x1b[200~", 6);
        // Переводы строк как Enter: \n в \r, как у xterm.
        char tmp[512];
        int k = 0;
        for (int i = 0; i < n; ++i) {
            if (s[i] == '\r' && i + 1 < n && s[i + 1] == '\n') continue;
            tmp[k++] = s[i] == '\n' ? '\r' : s[i];
            if (k == (int)sizeof(tmp)) { send(tmp, k); k = 0; }
        }
        send(tmp, k);
        if (scr.bracketedPaste()) send("\x1b[201~", 6);
    }

    void onPaste() override { paste(); }

    void cellAt(int x, int y, int& line, int& col) const {
        line = firstVisible() + iclamp((y - vtw::PAD) / ch, 0, scr.rows() - 1);
        col = iclamp((x - vtw::PAD + cw / 2) / cw, 0, scr.cols());
    }

    void onMouse(const MouseEvent& e) override {
        if (e.type == MOUSE_WHEEL) { scrollBy(e.wheel > 0 ? 3 : -3); return; }
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
            cellAt(e.x, e.y, selL0, selC0);
            selL1 = selL0; selC1 = selC0;
            selecting = true;
            invalidate();
        } else if (e.type == MOUSE_MOVE && selecting) {
            cellAt(e.x, e.y, selL1, selC1);
            invalidate();
        } else if (e.type == MOUSE_UP && selecting) {
            selecting = false;
            if (selL0 == selL1 && selC0 == selC1) selL0 = -1;
            invalidate();
        } else if (e.type == MOUSE_DOWN && e.button == BTN_MIDDLE) {
            paste();
        }
    }

    int cursorAt(int, int) override { return CUR_TEXT; }

    bool onKey(const KeyEvent& e) override {
        using namespace keyboard;
        if (!e.down) return false;
        bool ctrl = e.mods & M_CTRL, shift = e.mods & M_SHIFT;
        if (ctrl && shift && (e.key == 'c' || e.key == 'C' || e.cp == 'C')) { copySelection(); return true; }
        if (ctrl && shift && (e.key == 'v' || e.key == 'V' || e.cp == 'V')) { paste(); return true; }
        if (shift && (e.key == K_PGUP || e.key == K_PGDN)) { scrollBy(e.key == K_PGUP ? scr.rows() - 1 : -(scr.rows() - 1)); return true; }
        if (exited) {                         // не любая: иначе Alt из Alt+F4 закроет это окно, а F4 следующее
            if (e.key == K_ENTER || e.key == K_ESC || (ctrl && e.key == 'd')) { close(); return true; }
            return false;
        }
        vt::Key k = vtw::mapKey(e.key);
        u32 cp = e.cp;
        // Ctrl+буква приходит с русской раскладкой кириллицей: берём латинскую клавишу.
        if (ctrl && e.key < 0x100 && e.key >= 'a' && e.key <= 'z') cp = e.key;
        if (k == vt::K_NONE && !cp) return false;
        char out[16];
        int n = vt::encodeKey(k, cp, vtw::mapMods(e.mods), scr.appCursorKeys(), out);
        if (n <= 0) return false;
        if (scroll) { scroll = 0; invalidate(); }
        if (selL0 >= 0) { selL0 = -1; invalidate(); }
        send(out, n);
        return true;
    }
};
}
