// ЫвакОС - Терминал Linux: окно с псевдотерминалом для программ из корня Linux. В отличие
// от обычного Терминала (построчный, свой шелл) здесь настоящий xterm: сырой ввод, цвета,
// курсор, второй экран. Нужен полноэкранным программам: Claude Code, vim, htop.
#include "applist.hpp"
#include "fileutil.hpp"
#include "../apps/vt.hpp"
#include "../lx/lx.hpp"
#include "../fs/ramfs.hpp"
#include "../drivers/keyboard.hpp"
#include "../ui/widgets.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

const u32 BG = 0x141923, FG = 0xEDE6D6;
constexpr int PAD = 8;
constexpr int PUMP_MS = 16;
constexpr int READ_PER_TICK = 256 * 1024;     // за тик забираем не больше: окно не должно вставать
constexpr int SYNC_MAX_TICKS = 12;            // синхронный вывод дольше 200 мс - рисуем всё равно

vt::Key mapKey(u16 k) {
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

u8 mapMods(u8 m) {
    u8 r = 0;
    if (m & keyboard::M_SHIFT) r |= vt::M_SHIFT;
    if (m & keyboard::M_ALT) r |= vt::M_ALT;
    if (m & keyboard::M_CTRL) r |= vt::M_CTRL;
    return r;
}

u32 mix(u32 a, u32 b, int pct) {
    auto ch = [&](int sh) { return (((a >> sh) & 0xFF) * (100 - pct) + ((b >> sh) & 0xFF) * pct) / 100; };
    return (ch(16) << 16) | (ch(8) << 8) | ch(0);
}

class LxTerm : public Window {
public:
    vt::Screen scr;
    int pid = -1;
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

    explicit LxTerm(const char* title) : Window(title, 980, 620) {
        solidBg = true;
        scopy(baseTitle, title, sizeof(baseTitle));
        f = font(14, REGULAR, MONO);
        fb = font(14, BOLD, MONO);
        cw = (advance64(f, 'M') + 32) >> 6;
        ch = lineHeight(f) + 2;
        minW = 360; minH = 200;
        setIcon("app-terminal");
    }

    ~LxTerm() override { stop(); }

    Color background() const override { return rgb(BG); }

    int gridCols() const { return imax(20, (clientW() - 2 * PAD) / imax(1, cw)); }
    int gridRows() const { return imax(5, (clientH() - 2 * PAD) / imax(1, ch)); }

    bool start(const char* root, const char* path, int argc, const char* const* argv,
               const lx::Mount* mounts, int nmounts, const char* cwd, char* err, int errCap) {
        if (!scr.init(gridCols(), gridRows())) { scopy(err, "нет памяти под экран", errCap); return false; }
        scr.setDefaultColors(FG, BG);
        pid = lx::spawnMounted(root, path, cwd, argc, argv, mounts, nmounts, err, errCap, nullptr,
                               scr.cols(), scr.rows());
        if (pid < 0) return false;
        setTimer(PUMP_MS);
        return true;
    }

    void stop() {
        if (pid < 0) return;
        if (lx::running(pid)) lx::kill(pid);
        lx::reap(pid);
        pid = -1;
    }

    bool onCloseRequest() override { stop(); return true; }

    void onResize() override {
        if (scr.cols()) {
            scr.resize(gridCols(), gridRows());
            if (pid >= 0) lx::ptyResize(pid, scr.cols(), scr.rows());
        }
        invalidate();
    }

    void send(const char* s, int n) { if (pid >= 0 && n > 0 && !exited) lx::ptyInput(pid, s, n); }

    void pump() {
        if (pid < 0) return;
        static char buf[8192];
        int total = 0;
        while (total < READ_PER_TICK) {
            int n = lx::readOutput(pid, buf, sizeof(buf));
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
        if (!exited && !lx::running(pid) && total == 0) {
            exited = true;
            char msg[96] = "\r\n\x1b[2m[программа завершилась, код ";
            int l = (int)strlen(msg);
            int code = lx::exitCode(pid), k = 0;
            char d[12];
            do { d[k++] = (char)('0' + code % 10); code /= 10; } while (code > 0);
            while (k) msg[l++] = d[--k];
            scopy(msg + l, "]\x1b[0m\r\n", (int)sizeof(msg) - l);
            scr.feed(msg, (int)strlen(msg));
            lx::reap(pid);
            pid = -1;
        }
        if (strcmp(seenTitle, scr.title())) {
            scopy(seenTitle, scr.title(), sizeof(seenTitle));
            setTitle(seenTitle[0] ? seenTitle : baseTitle);
        }
    }

    void onTimer() override {
        pump();
        if (scr.version() == seenVer) return;
        // Программа собирает кадр (?2026): не рисуем полкадра, но и не ждём вечно.
        if (scr.synchronized() && ++syncTicks < SYNC_MAX_TICKS) return;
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
        if (c == vt::COLOR_DEFAULT) return rgb(isFg ? FG : BG);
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
            int y = PAD + r * ch;
            for (int x = 0; x < len && x < scr.cols(); ++x) {
                const vt::Cell& c = cells[x];
                if (c.attr & vt::A_WIDE_TAIL) continue;
                u32 fgv = c.fg, bgv = c.bg;
                Color fgc = resolve(fgv, true), bgc = resolve(bgv, false);
                if (c.attr & vt::A_INVERSE) { Color t = fgc; fgc = bgc; bgc = t; }
                bool cursorHere = scroll == 0 && l - hist == scr.cursorY() && x == scr.cursorX() && scr.cursorVisible();
                if (cursorHere && focused()) { Color t = fgc; fgc = bgc; bgc = t; }
                if (selected(l, x)) bgc = rgb(mix(bgc & 0xFFFFFF, 0x6A7AA0, 60));
                int w = (c.attr & vt::A_WIDE) ? 2 : 1;
                Rect cell(PAD + x * cw, y, cw * w, ch);
                if (bgc != rgb(BG) || cursorHere) p.fill(cell, bgc);
                if (cursorHere && !focused()) p.strokeRound(cell, 1, 1, rgb(FG));
                if (c.attr & vt::A_DIM) fgc = rgb(mix(fgc & 0xFFFFFF, bgc & 0xFFFFFF, 45));
                if ((c.attr & vt::A_HIDDEN) || c.cp == ' ' || !c.cp) continue;
                char u[4];
                int n = utf8Encode(c.cp, u);
                p.text(cell.x, y + 1, u, (c.attr & vt::A_BOLD) ? fb : f, fgc, n);
                if (c.attr & vt::A_UNDER) p.hline(cell.x, y + ch - 2, cell.w, fgc);
                if (c.attr & vt::A_STRIKE) p.hline(cell.x, y + ch / 2, cell.w, fgc);
            }
            // Курсор за концом короткой строки истории не нужен; на экране - пустая клетка.
            if (scroll == 0 && l - hist == scr.cursorY() && scr.cursorVisible() && scr.cursorX() >= len) {
                Rect cell(PAD + scr.cursorX() * cw, y, cw, ch);
                if (focused()) p.fill(cell, rgb(FG)); else p.strokeRound(cell, 1, 1, rgb(FG));
            }
        }
        p.restore(st);
        if (hist > 0 && scroll > 0) {
            int total = totalLines();
            int trackH = clientH() - 16;
            int th = imax(30, trackH * rows / imax(1, total));
            int ty = 8 + (trackH - th) * (hist - scroll) / imax(1, hist);
            p.fillRound(Rect(clientW() - 10, ty, 5, th), 2.5f, rgba(FG, 110));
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

    void cellAt(int x, int y, int& line, int& col) const {
        line = firstVisible() + iclamp((y - PAD) / ch, 0, scr.rows() - 1);
        col = iclamp((x - PAD + cw / 2) / cw, 0, scr.cols());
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
        if (exited) { close(); return true; }
        vt::Key k = mapKey(e.key);
        u32 cp = e.cp;
        // Ctrl+буква приходит с русской раскладкой кириллицей: берём латинскую клавишу.
        if (ctrl && e.key < 0x100 && e.key >= 'a' && e.key <= 'z') cp = e.key;
        if (k == vt::K_NONE && !cp) return false;
        char out[16];
        int n = vt::encodeKey(k, cp, mapMods(e.mods), scr.appCursorKeys(), out);
        if (n <= 0) return false;
        if (scroll) { scroll = 0; invalidate(); }
        if (selL0 >= 0) { selL0 = -1; invalidate(); }
        send(out, n);
        return true;
    }
};
}  // namespace

Window* launchLinuxTerminal(const char* path, int argc, const char* const* argv, const char* title) {
    char root[256];
    if (!linuxRootPath(root, sizeof(root))) {
        notify(title, "Нужен слой Linux: поставьте его в окне \"Программы Linux\"", "shield-alert", N_WARN);
        return nullptr;
    }
    char home[256];
    fs::pathOf(homeDir(), home, sizeof(home));
    // Терминал видит все поставленные программы сразу.
    const lx::Mount mounts[] = { { "/media/home", home }, { "/", "/linux/apps" } };
    auto* w = new LxTerm(title);
    if (!w) return nullptr;
    char err[160] = {};
    if (!w->start(root, path, argc, argv, mounts, 2, "/media/home", err, sizeof(err))) {
        char msg[220] = "Не запустилась: ";
        int l = (int)strlen(msg);
        scopy(msg + l, err, (int)sizeof(msg) - l);
        notify(title, msg, "shield-alert", N_WARN);
        w->destroy();
        return nullptr;
    }
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}

namespace {
// Свежая версия, которую поставил сам Claude Code (обновление пишет в ~/.local), лучше
// той, что пришла с системой. /root программы - на разделе данных или в памяти.
const char* claudePath(const char* root) {
    char p[300];
    scopy(p, root, sizeof(p));
    int l = (int)strlen(p);
    scopy(p + l, "/root/.local/bin/claude", (int)sizeof(p) - l);
    if (fs::resolve(p, nullptr)) return "/root/.local/bin/claude";
    char mounted[300];
    lx::userRootDir(mounted, sizeof(mounted));
    l = (int)strlen(mounted);
    scopy(mounted + l, "/.local/bin/claude", (int)sizeof(mounted) - l);
    if (fs::resolve(mounted, nullptr)) return "/root/.local/bin/claude";
    return "/opt/claude";
}
}

Window* launchClaudeCode(int argc, const char* const* argv) {
    char root[256];
    const char* path = linuxRootPath(root, sizeof(root)) ? claudePath(root) : "/opt/claude";
    const char* args[16] = { "claude" };
    int n = 1;
    for (int i = 0; i < argc && n < 15; ++i) args[n++] = argv[i];
    args[n] = nullptr;
    return launchLinuxTerminal(path, n, args, "Claude Code");
}

Window* launchClaude(const char*) { return launchClaudeCode(0, nullptr); }

Window* launchLxTerm(const char*) {
    const char* argv[3] = { "bash", "-l", nullptr };
    return launchLinuxTerminal("/bin/bash", 2, argv, "Терминал Linux");
}
}
