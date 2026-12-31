// ЫвакОС - текстовый режим (сборка "Текст"). Честно текстовый: ни окон, ни
// композитора. Экран - буфер клеток (textvideo.cpp), ввод берётся прямо у драйверов
// клавиатуры и мыши. Сверху меню, снизу подсказки клавиш, посередине один экран:
// Консоль, Командир, Редактор, Python, Система. Мышь - инверсная клетка, как в DOS.
#include "../ui/locale.hpp"
#include "sshd.hpp"
#include "applist.hpp"
#include "text_grid.hpp"
#include "text_commander.hpp"
#include "text_editor.hpp"
#include "text_telegram.hpp"
#include "text_player.hpp"
#include "../media/media.hpp"
#include "../apps/shell.hpp"
#include "../apps/term.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/mouse.hpp"
#include "../drivers/rtc.hpp"
#include "../drivers/hwinfo.hpp"
#include "../mem/pmm.hpp"
#include "../net/net.hpp"
#include "../cpu/pit.hpp"
#include "../profile.hpp"
#include "../version.hpp"

namespace yvak::desk {
namespace {
using namespace tgrid;

enum Mode { M_CONSOLE, M_COMMANDER, M_SYSTEM, M_VIEW, M_EDIT, M_HELP, M_LOGIN, M_TG, M_PLAYER };

struct MenuItem { const char* label; int mode; };
constexpr int MENU_PYTHON = 100, MENU_LOGOUT = 101;
const MenuItem MENU[] = {
    { "Alt+1 Консоль", M_CONSOLE }, { "Alt+2 Командир", M_COMMANDER }, { "Alt+3 Ыпитон", MENU_PYTHON },
    { "Alt+4 Система", M_SYSTEM }, { "Alt+5 Ывакграм", M_TG }, { "Alt+6 Плеер", M_PLAYER }, { "Alt+7 Выход", MENU_LOGOUT }, { "F1 Справка", M_HELP },
};
constexpr int NMENU = sizeof(MENU) / sizeof(MENU[0]);

// REPL поверх input() и exec(): у MicroPython в ядре нет своего, а этот умеет
// многострочные блоки (до пустой строки) и печатает значение выражения.
const char REPL_SRC[] =
    "import sys\n"
    "g = {'__name__': '__main__'}\n"
    "print('MicroPython в ЫвакОС. Блок заканчивается пустой строкой, выход: exit()')\n"
    "buf = ''\n"
    "while True:\n"
    "    try:\n"
    "        line = input('... ' if buf else '>>> ')\n"
    "    except EOFError:\n"
    "        break\n"
    "    if not buf and line.strip() in ('exit()', 'quit()', 'выход'):\n"
    "        break\n"
    "    if buf or line.rstrip().endswith(':'):\n"
    "        buf += line + '\\n'\n"
    "        if line.strip():\n"
    "            continue\n"
    "        src, buf = buf, ''\n"
    "    else:\n"
    "        src = line\n"
    "    if not src.strip():\n"
    "        continue\n"
    "    try:\n"
    "        try:\n"
    "            r = eval(src, g)\n"
    "            if r is not None:\n"
    "                print(repr(r))\n"
    "        except SyntaxError:\n"
    "            exec(src, g)\n"
    "    except Exception as e:\n"
    "        sys.print_exception(e)\n"
    "print('Python закрыт')\n";
constexpr const char* REPL_PATH = "/tmp/yvak-repl.py";

constexpr u64 FRAME_MS = 40;       // 25 кадров в секунду хватает с запасом
constexpr u64 BLINK_MS = 500;
constexpr u64 NOTE_MS = 6000;      // сколько держится уведомление в нижней строке

u8 termColor(u8 a) {
    switch (a) {
        case term::C_ACCENT: return LGREEN;
        case term::C_DIM: return DGRAY;
        case term::C_ERROR: return LRED;
        case term::C_OK: return LGREEN;
        case term::C_WARN: return YELLOW;
        case term::C_INFO: return LCYAN;
        case term::C_BOLD: return WHITE;
        case term::C_RED: return LRED;
        case term::C_BLUE: return LBLUE;
        default: return GRAY;
    }
}

void scopy(char* d, const char* s, int cap) { int i = 0; for (; s && s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { s = ui::locale::part(s); int i = 0; while (d[i]) ++i; for (int k = 0; s && s[k] && i < cap - 1; ++k) d[i++] = s[k]; d[i] = 0; }
void scatNum(char* d, u64 v, int cap) {
    char t[24]; int k = 0;
    do { t[k++] = static_cast<char>('0' + v % 10); v /= 10; } while (v && k < 22);
    char o[24]; int n = 0; while (k) o[n++] = t[--k]; o[n] = 0;
    scat(d, o, cap);
}

void typeCommand(const char* cmd) {
    for (const char* p = cmd; *p;) { u32 cp; int k = utf8Decode(p, -1, cp); if (k <= 0) break; p += k; shell::onKey(cp, 0, 0); }
    shell::onKey('\n', keyboard::K_ENTER, 0);
}

bool isTextFile(fs::Node* f) {
    if (!f || f->isDir) return false;
    if (!f->data && f->ext) fs::load(f);
    if (!f->data) return true;
    u64 n = f->size < 4096 ? f->size : 4096;
    for (u64 i = 0; i < n; ++i) if (f->data[i] == 0) return false;
    return true;
}

class TextUi {
public:
    bool loggedIn() const { return mode_ != M_LOGIN && shell::hasUser(); }
    void start() {
        tvideo::init();
        cols_ = tvideo::cols(); rows_ = tvideo::rows();
        term::resize(cols_);
        mx_ = cols_ / 2; my_ = rows_ / 2;
        cmd_.init(shell::hasUser() ? shell::userHome() : "/", "/");
        char us[shell::USERS_MAX][shell::USER_LOGIN_MAX];
        mode_ = (!shell::hasUser() || passwordSet() || shell::listUsers(us, shell::USERS_MAX) > 1) ? M_LOGIN : M_CONSOLE;
    }

    void tick() {
        tg_.tick();
        player_.tick();
        pollKeys();
        pollMouse();
        u64 now = pit::ticks();
        if (now - lastBlink_ >= BLINK_MS) { blink_ = !blink_; lastBlink_ = now; }
        if (term::version() != seenVer_) { seenVer_ = term::version(); scroll_ = 0; }
        if (now - lastFrame_ < FRAME_MS) return;
        lastFrame_ = now;
        Grid g;
        paint(g);
        tvideo::setMouseCell(mouseSeen_ ? mx_ : -1, my_);
        tvideo::flush();
    }

    void note(const char* title, const char* text) {
        scopy(note_, title, sizeof(note_));
        if (text && text[0]) { scat(note_, ": ", sizeof(note_)); scat(note_, text, sizeof(note_)); }
        noteAt_ = pit::ticks();
    }

private:
    int cols_ = 80, rows_ = 25;
    int mode_ = M_CONSOLE;
    int menuX_[NMENU + 1] = {};
    int scroll_ = 0;
    u64 seenVer_ = 0, lastBlink_ = 0, lastFrame_ = 0, noteAt_ = 0;
    bool blink_ = true;
    Commander cmd_;
    Editor ed_;
    TextTg tg_;
    TextPlayer player_;
    char viewPath_[256] = "";
    int viewTop_ = 0;
    char login_[64] = "";
    int loginLen_ = 0;
    char loginMsg_[96] = "";
    char note_[200] = "";
    // Мышь в клетках. Относительную копим в точках, чтобы медленное движение не терялось.
    int mx_ = 0, my_ = 0, accX_ = 0, accY_ = 0;
    bool mouseSeen_ = false, btnDown_ = false;
    u64 lastClick_ = 0;
    int lastClickC_ = -1, lastClickR_ = -1;

    // --- ввод ---------------------------------------------------------------

    void pollKeys() {
        keyboard::tick();
        keyboard::Event ke;
        while (keyboard::pollEvent(ke)) {
            ui::KeyEvent e{ ke.cp, ke.key, ke.mods, ke.down != 0 };
            if (e.down) onKey(e);
        }
    }

    void pollMouse() {
        int cellW = 8 * tvideo::scale(), cellH = 16 * tvideo::scale();
        const fb::Framebuffer& f = fb::get();
        if (mouse::absolute()) {
            mouse::Abs a;
            while (mouse::pollAbs(a)) {
                int x = static_cast<int>(static_cast<i64>(a.x) * static_cast<i64>(f.width) / 65536);
                int y = static_cast<int>(static_cast<i64>(a.y) * static_cast<i64>(f.height) / 65536);
                int ox = (static_cast<int>(f.width) - cols_ * cellW) / 2, oy = (static_cast<int>(f.height) - rows_ * cellH) / 2;
                moveTo((x - ox) / cellW, (y - oy) / cellH);
                button(a.left, a.dz);
            }
        }
        mouse::Delta d;
        while (mouse::poll(d)) {
            accX_ += d.dx * 2; accY_ += d.dy * 2;
            int dc = accX_ / cellW, dr = accY_ / cellH;
            accX_ -= dc * cellW; accY_ -= dr * cellH;
            moveTo(mx_ + dc, my_ + dr);
            button(d.left, d.dz);
        }
    }

    void moveTo(int c, int r) {
        mouseSeen_ = true;
        mx_ = imax(0, imin(cols_ - 1, c));
        my_ = imax(0, imin(rows_ - 1, r));
    }

    void button(bool left, int dz) {
        if (dz) onWheel(dz);
        if (left && !btnDown_) {
            u64 now = pit::ticks();
            bool dbl = now - lastClick_ < 400 && mx_ == lastClickC_ && my_ == lastClickR_;
            lastClick_ = now; lastClickC_ = mx_; lastClickR_ = my_;
            onClick(mx_, my_, dbl);
        }
        btnDown_ = left;
    }

    void onWheel(int dz) {
        if (mode_ == M_CONSOLE) scroll_ = imax(0, scroll_ + (dz > 0 ? 3 : -3));
        if (mode_ == M_VIEW) viewTop_ = imax(0, viewTop_ + (dz > 0 ? -3 : 3));
        if (mode_ == M_PLAYER) player_.wheel(dz);
    }

    void onClick(int col, int row, bool dbl) {
        if (mode_ == M_LOGIN) return;
        if (row == 0) {
            for (int i = 0; i < NMENU; ++i) if (col >= menuX_[i] && col < menuX_[i + 1]) { choose(MENU[i].mode); return; }
            return;
        }
        if (mode_ == M_PLAYER) { player_.click(col, row, dbl); return; }
        if (mode_ == M_COMMANDER) { char buf[300]; handleReq(cmd_.click(col, row, dbl, buf, sizeof(buf)), buf); }
    }

    void onKey(const ui::KeyEvent& e) {
        using namespace keyboard;
        bool alt = e.mods & M_ALT, ctrl = e.mods & M_CTRL;
        if (mode_ == M_LOGIN) { loginKey(e); return; }
        if (mode_ == M_EDIT) { if (!ed_.key(e)) { mode_ = M_COMMANDER; cmd_.refresh(); } return; }
        if (mode_ == M_TG && !alt) { if (!tg_.key(e)) choose(M_CONSOLE); return; }
        if (mode_ == M_PLAYER && !alt && !ctrl && e.key != K_F1) { if (!player_.key(e)) choose(M_CONSOLE); return; }
        // F1 Справка последняя и по Alt не открывается, поэтому NMENU - 1.
        if (alt && e.key >= '1' && e.key <= '0' + NMENU - 1) { choose(MENU[e.key - '1'].mode); return; }
        if (ctrl && e.key == 'o') { choose(mode_ == M_COMMANDER ? M_CONSOLE : M_COMMANDER); return; }
        if (e.key == K_F1 && mode_ != M_COMMANDER) { choose(M_HELP); return; }
        switch (mode_) {
            case M_COMMANDER: { char buf[300]; handleReq(cmd_.key(e, buf, sizeof(buf)), buf); break; }
            case M_VIEW: viewKey(e); break;
            case M_SYSTEM: case M_HELP: if (e.key == K_ESC) choose(M_CONSOLE); break;
            default: consoleKey(e); break;
        }
    }

    void choose(int m) {
        if (m == MENU_LOGOUT) {
            if (shell::jobActive()) return;          // команда ещё идёт от имени текущего
            player_.forget();
            sshd::userLeft();
            mode_ = M_LOGIN;
            loginLen_ = 0; login_[0] = 0;
            scopy(loginMsg_, "Вы вышли. Tab - другой пользователь", sizeof(loginMsg_));
            return;
        }
        if (m == MENU_PYTHON) {
            mode_ = M_CONSOLE;
            if (!shell::jobActive()) {
                fs::writePath(REPL_PATH, REPL_SRC, sizeof(REPL_SRC) - 1);
                typeCommand("python /tmp/yvak-repl.py");
            }
        } else {
            mode_ = m;
            if (m == M_COMMANDER) cmd_.refresh();
            if (m == M_TG) tg_.open();
            if (m == M_PLAYER) player_.open();
        }
        scroll_ = 0;
    }

    // Окон тут нет, поэтому всё, что в графике открылось бы программой, открываем сами:
    // текст - в просмотре или редакторе, остальное объясняем строкой внизу.
    void handleReq(Commander::Req r, const char* arg) {
        switch (r) {
            case Commander::RUN: mode_ = M_CONSOLE; typeCommand(arg); break;
            case Commander::EDIT: ed_.open(arg); mode_ = M_EDIT; break;
            case Commander::VIEW: case Commander::OPEN: {
                fs::Node* f = fs::lookup(arg, nullptr);
                if (f && !f->isDir && media::isAudioName(f->name)) { choose(M_PLAYER); player_.playFile(f); break; }
                f = fs::resolve(arg, nullptr);
                if (!isTextFile(f)) { note("Это не текст", "картинки, видео и PDF показывает графическая сборка"); break; }
                scopy(viewPath_, arg, sizeof(viewPath_)); viewTop_ = 0; mode_ = M_VIEW;
                break;
            }
            default: break;
        }
    }

    void consoleKey(const ui::KeyEvent& e) {
        using namespace keyboard;
        int page = rows_ - 4;
        if ((e.mods & M_SHIFT) && (e.key == K_PGUP || e.key == K_PGDN)) {
            scroll_ = imax(0, scroll_ + (e.key == K_PGUP ? page : -page));
            return;
        }
        scroll_ = 0;
        blink_ = true;
        terminalKey(e);
    }

    void viewKey(const ui::KeyEvent& e) {
        using namespace keyboard;
        int page = rows_ - 4;
        switch (e.key) {
            case K_ESC: case K_F3: case K_F10: mode_ = M_COMMANDER; break;
            case K_F4: ed_.open(viewPath_); mode_ = M_EDIT; break;
            case K_UP: viewTop_ = imax(0, viewTop_ - 1); break;
            case K_DOWN: ++viewTop_; break;
            case K_PGUP: viewTop_ = imax(0, viewTop_ - page); break;
            case K_PGDN: case ' ': viewTop_ += page; break;
            case K_HOME: viewTop_ = 0; break;
            default: break;
        }
    }

    // Tab - следующий пользователь, по алфавиту по кругу.
    void nextUser() {
        char us[shell::USERS_MAX][shell::USER_LOGIN_MAX];
        int n = shell::listUsers(us, shell::USERS_MAX);
        if (n < 2) return;
        const char* best = nullptr; const char* first = nullptr;
        for (int i = 0; i < n; ++i) {
            if (!first || strcmp(us[i], first) < 0) first = us[i];
            if (strcmp(us[i], shell::userLogin()) > 0 && (!best || strcmp(us[i], best) < 0)) best = us[i];
        }
        if (shell::switchUser(best ? best : first)) userSwitched();
        loginLen_ = 0; login_[0] = 0; loginMsg_[0] = 0;
    }

    void loginKey(const ui::KeyEvent& e) {
        using namespace keyboard;
        if (e.key == K_TAB && shell::hasUser()) {
            // Клиент Ывакграма остановить нельзя, он так и остался бы у прежнего.
            if (telegramRunning()) { scopy(loginMsg_, "Работает Ывакграм: другой пользователь - после перезагрузки", sizeof(loginMsg_)); return; }
            nextUser();
            return;
        }
        if (e.key == K_ENTER) {
            if (!shell::hasUser()) {
                if (!loginLen_) { scopy(loginMsg_, "Имя не может быть пустым", sizeof(loginMsg_)); return; }
                shell::createProfile(login_, login_, nullptr);
                enterSession();
            } else if (checkPassword(login_)) enterSession();
            else scopy(loginMsg_, "Пароль не подошёл. Ещё раз.", sizeof(loginMsg_));
            loginLen_ = 0; login_[0] = 0;
            return;
        }
        if (e.key == K_BACKSPACE) {
            while (loginLen_ > 0 && (static_cast<u8>(login_[loginLen_ - 1]) & 0xC0) == 0x80) --loginLen_;
            if (loginLen_) --loginLen_;
            login_[loginLen_] = 0;
            return;
        }
        if (e.cp >= ' ' && loginLen_ < static_cast<int>(sizeof(login_)) - 5) { loginLen_ += utf8Encode(e.cp, login_ + loginLen_); login_[loginLen_] = 0; }
    }

    void enterSession() {
        mode_ = M_CONSOLE;
        cmd_.init(shell::userHome(), "/");
        loginMsg_[0] = 0;
    }

    // --- вывод --------------------------------------------------------------

    void paint(Grid& g) {
        g.fill(0, 0, cols_, rows_, BLACK);
        paintMenu(g);
        switch (mode_) {
            case M_COMMANDER: cmd_.paint(g, 0, 1, cols_, rows_ - 2); break;
            case M_EDIT: ed_.paint(g, 0, 1, cols_, rows_ - 1); return;   // у редактора своя нижняя строка
            case M_SYSTEM: paintSystem(g); break;
            case M_VIEW: paintView(g); break;
            case M_HELP: paintHelp(g); break;
            case M_LOGIN: paintLogin(g); break;
            case M_TG: tg_.paint(g, 0, 1, cols_, rows_ - 2); break;
            case M_PLAYER: player_.paint(g, 0, 1, cols_, rows_ - 2); break;
            default: paintConsole(g); break;
        }
        paintKeys(g);
    }

    void paintMenu(Grid& g) {
        g.fill(0, 0, cols_, 1, CYAN);
        const char* name = profile::info().name;
        int x = 2 + cpCount(name) + 2;
        // Не влезает до часов - пишем без "Alt+": "1 Консоль". На 80 колонках тесно и так:
        // тогда без имени сборки и вплотную, "1Консоль".
        int full = x, brief = x;
        for (int i = 0; i < NMENU; ++i) {
            const int n = cpCount(MENU[i].label);
            full += n + 3;
            brief += n + 3 - (MENU[i].label[0] == 'A' ? 4 : 0);
        }
        const bool shortLabels = full > cols_ - 7, tight = brief > cols_ - 7;
        if (tight) x = 0; else g.text(1, 0, name, BLACK, CYAN);
        for (int i = 0; i < NMENU; ++i) {
            menuX_[i] = x;
            bool on = MENU[i].mode == mode_ || (MENU[i].mode == M_COMMANDER && (mode_ == M_VIEW || mode_ == M_EDIT));
            const char* lab = MENU[i].label;
            if (shortLabels && lab[0] == 'A' && lab[1] == 'l' && lab[2] == 't' && lab[3] == '+') lab += 4;
            char one[48];
            if (tight) {
                int k = 0;
                for (int j = 0; lab[j] && k < static_cast<int>(sizeof(one)) - 1; ++j) if (lab[j] != ' ') one[k++] = lab[j];
                one[k] = 0;
                lab = one;
            }
            int w = cpCount(lab) + (tight ? 1 : 2);
            g.fill(x, 0, w, 1, on ? BLACK : CYAN);
            g.text(x + (tight ? 0 : 1), 0, lab, on ? LCYAN : BLACK, on ? BLACK : CYAN);
            x += w + (tight ? 0 : 1);
        }
        menuX_[NMENU] = x;
        rtc::DateTime d = rtc::local();
        char hm[8] = { static_cast<char>('0' + d.hour / 10), static_cast<char>('0' + d.hour % 10), ':',
                       static_cast<char>('0' + d.minute / 10), static_cast<char>('0' + d.minute % 10), 0 };
        g.text(cols_ - 6, 0, hm, BLACK, CYAN);
    }

    void paintKeys(Grid& g) {
        int r = rows_ - 1;
        g.fill(0, r, cols_, 1, BLACK);
        if (note_[0] && pit::ticks() - noteAt_ < NOTE_MS) { g.text(0, r, note_, YELLOW, RED, cols_); return; }
        if (mode_ == M_LOGIN) return;
        if (mode_ == M_TG) { g.text(1, r, tg_.keysHint(), GRAY, BLACK, cols_ - 2); return; }
        if (mode_ == M_PLAYER) { g.text(1, r, player_.keysHint(), GRAY, BLACK, cols_ - 2); return; }
        static const char* const CONSOLE[] = { "Справка" };
        static const char* const COMMANDER[] = { "", "", "Смотр", "Правка", "Копия", "Перенос", "Папка", "Удал", "", "" };
        static const char* const VIEW[] = { "", "", "Выход", "Правка", "", "", "", "", "", "Выход" };
        const char* const* k = mode_ == M_COMMANDER ? COMMANDER : mode_ == M_VIEW ? VIEW : CONSOLE;
        int nslots = (mode_ == M_COMMANDER || mode_ == M_VIEW) ? 10 : 1;
        int slot = cols_ / 10;
        for (int i = 0; i < nslots; ++i) {
            char num[4] = { static_cast<char>(i == 9 ? '1' : '1' + i), static_cast<char>(i == 9 ? '0' : 0), 0, 0 };
            g.text(i * slot, r, num, GRAY, BLACK);
            g.text(i * slot + (i == 9 ? 2 : 1), r, k[i], BLACK, CYAN, slot - (i == 9 ? 3 : 2));
        }
        if (nslots == 1) g.text(slot + 2, r, "Ctrl+O Командир  Shift+PgUp листать  Esc остановить программу", GRAY, BLACK, cols_ - slot - 2);
    }

    void paintConsole(Grid& g) {
        int top = 1, h = rows_ - 2;
        int last = term::lineCount() - 1;
        int lastLen = 0;
        const term::Cell* lc = term::line(last, lastLen);
        static term::Cell tail[1400];
        int nt = 0, caret = -1;
        for (int i = 0; i < lastLen && nt < 1400; ++i) tail[nt++] = lc[i];
        if (shell::inputActive()) {
            const char* pr = shell::prompt();
            for (int i = 0; pr[i] && nt < 1400;) { u32 cp; i += utf8Decode(pr + i, -1, cp); tail[nt++] = { cp, term::C_ACCENT }; }
            char in[1100];
            shell::input(in, sizeof(in));
            int ic = shell::inputCaret(), k = 0;
            for (int i = 0; in[i] && nt < 1400; ++k) {
                if (k == ic) caret = nt;
                u32 cp; i += utf8Decode(in + i, -1, cp); tail[nt++] = { cp, 0 };
            }
            if (caret < 0) caret = nt;
        } else caret = nt;
        int tailRows = imax(1, (nt + cols_) / cols_);
        int total = last + tailRows;
        scroll_ = imin(scroll_, imax(0, total - h));
        int first = imax(0, total - h - scroll_);
        for (int vr = first; vr < first + h && vr < total; ++vr) {
            int y = top + vr - first;
            const term::Cell* cells; int len;
            int start = 0;
            if (vr < last) cells = term::line(vr, len);
            else { start = (vr - last) * cols_; cells = tail + start; len = imax(0, imin(cols_, nt - start)); }
            for (int c = 0; c < len && c < cols_; ++c) put(c, y, cells[c].cp ? cells[c].cp : ' ', termColor(cells[c].attr), BLACK);
            // Курсор - мигающий нижний полублок, как у VGA.
            if (vr >= last && blink_ && caret >= start && caret < start + cols_) {
                Cell cl = get(caret - start, y);
                if (cl.cp == ' ') put(caret - start, y, 0x2584, GRAY, BLACK);
                else put(caret - start, y, cl.cp, BLACK, GRAY);
            }
        }
        if (scroll_) g.text(cols_ - 30, top, " листаю, любая клавиша - вниз ", BLACK, YELLOW);
    }

    void paintView(Grid& g) {
        g.box(0, 1, cols_, rows_ - 2, LCYAN, BLUE, true, viewPath_);
        fs::Node* f = fs::resolve(viewPath_, nullptr);
        if (f && !f->isDir && !f->data && f->ext) fs::load(f);
        if (!f || !f->data) { g.text(2, 3, "Файл пустой или не прочитался", LRED, BLUE); return; }
        int h = rows_ - 4, line = 0, y = 2;
        const char* s = f->data;
        const char* end = f->data + f->size;
        char row[1024];
        while (s < end && y < 2 + h) {
            const char* e = s;
            while (e < end && *e != '\n') ++e;
            if (line >= viewTop_) {
                int n = imin(static_cast<int>(e - s), static_cast<int>(sizeof(row)) - 1);
                int o = 0;
                for (int i = 0; i < n; ++i) row[o++] = (s[i] == '\t' || s[i] == '\r') ? ' ' : s[i];
                row[o] = 0;
                g.text(1, y++, row, GRAY, BLUE, cols_ - 2);
            }
            ++line;
            s = e < end ? e + 1 : e;
        }
    }

    void paintSystem(Grid& g) {
        g.box(2, 2, cols_ - 4, rows_ - 4, WHITE, BLUE, true, "Система");
        char l[200];
        int y = 4;
        auto row = [&](const char* k, const char* v) { g.text(5, y, k, YELLOW, BLUE); g.text(22, y++, v, WHITE, BLUE, cols_ - 28); };
        scopy(l, YVAK_VERSION_FULL, sizeof(l)); row("Система", l);
        scopy(l, profile::info().name, sizeof(l)); scat(l, " - ", sizeof(l)); scat(l, profile::info().motto, sizeof(l)); row("Сборка", l);
        row("Процессор", hw::cpu().brand);
        l[0] = 0; scatNum(l, static_cast<u64>(hw::cpu().cores), sizeof(l)); scat(l, ", загрузка ", sizeof(l));
        scatNum(l, static_cast<u64>(hw::loadNow()), sizeof(l)); scat(l, "%", sizeof(l)); row("Ядер", l);
        l[0] = 0; scatNum(l, (pmm::totalBytes() - pmm::freeBytes()) >> 20, sizeof(l)); scat(l, " из ", sizeof(l));
        scatNum(l, pmm::totalBytes() >> 20, sizeof(l)); scat(l, " МБ", sizeof(l)); row("Память", l);
        u64 up = pit::ticks() / 1000;
        l[0] = 0; scatNum(l, up / 3600, sizeof(l)); scat(l, " ч ", sizeof(l)); scatNum(l, up / 60 % 60, sizeof(l)); scat(l, " мин", sizeof(l)); row("Работает", l);
        net::Netif* nif = net::primary();
        if (nif && nif->configured) { char ip[20]; net::ipStr(nif->ip, ip); scopy(l, ip, sizeof(l)); scat(l, "  (", sizeof(l)); scat(l, nif->desc, sizeof(l)); scat(l, ")", sizeof(l)); }
        else scopy(l, "нет связи", sizeof(l));
        row("Сеть", l);
        l[0] = 0; scatNum(l, static_cast<u64>(cols_), sizeof(l)); scat(l, "x", sizeof(l)); scatNum(l, static_cast<u64>(rows_), sizeof(l));
        scat(l, " символов, шрифт 8x16", sizeof(l));
        if (tvideo::scale() > 1) { scat(l, ", увеличение x", sizeof(l)); scatNum(l, static_cast<u64>(tvideo::scale()), sizeof(l)); }
        row("Экран", l);
        row("Пользователь", shell::hasUser() ? shell::userName() : "-");
        ++y;
        g.text(5, y++, "Полезное в консоли: help, ls, cd, cat, ping, wget, python файл.py, linux, top", GRAY, BLUE, cols_ - 10);
        g.text(5, y++, "Esc - назад в консоль", GRAY, BLUE);
    }

    void paintHelp(Grid& g) {
        g.box(4, 2, cols_ - 8, rows_ - 4, BLACK, GRAY, false, "Справка");
        static const char* const LINES[] = {
            "Текстовый режим ЫвакОС: только символы, без окон. Мышь - инверсная клетка.",
            "",
            "Alt+1  Консоль: тот же шелл, что в Терминале. help - список команд.",
            "Alt+2  Командир: две панели. Tab - другая панель, Enter - войти или открыть.",
            "       F3 смотреть, F4 править, F5 копировать, F6 перенести, F7 папка, F8 удалить.",
            "       Файл .py по Enter запускается в консоли.",
            "       Редактор: стрелки, Enter с отступом, Tab - 4 пробела, F2 сохранить, Esc выйти.",
            "Alt+3  Ыпитон: интерактивный, блок заканчивается пустой строкой, выход exit().",
            "Alt+4  Система: версия, процессор, память, сеть.",
            "Alt+5  Ывакграм: вход, чаты, переписка. Сессия общая с графическими сборками.",
            "Alt+6  Плеер: музыка из папки Музыка и с флешек, V меняет визуализатор.",
            "Alt+7  Выход: экран входа, Tab выбирает другого пользователя.",
            "Ctrl+O переключает Командир и консоль, как в Нортоне.",
            "",
            "Сеть, ping, wget, python, linux работают из консоли.",
            "Уведомления системы (флешка, сеть) появляются в нижней строке.",
            "",
            "Esc - назад.",
        };
        int y = 4;
        for (const char* s : LINES) g.text(7, y++, s, BLACK, GRAY, cols_ - 14);
    }

    void paintLogin(Grid& g) {
        int w = 60, h = 11, c = (cols_ - w) / 2, r = (rows_ - h) / 2;
        g.fill(0, 1, cols_, rows_ - 2, BLUE);
        g.box(c, r, w, h, WHITE, GRAY, true, profile::info().name);
        g.text(c + 3, r + 2, YVAK_VERSION_FULL, BLACK, GRAY, w - 6);
        bool newUser = !shell::hasUser();
        if (!newUser) {
            char who[96]; scopy(who, "Пользователь: ", sizeof(who)); scat(who, shell::userLogin(), sizeof(who));
            char us[shell::USERS_MAX][shell::USER_LOGIN_MAX];
            if (shell::listUsers(us, shell::USERS_MAX) > 1) scat(who, "  (Tab - другой)", sizeof(who));
            g.text(c + 3, r + 3, who, BLACK, GRAY, w - 6);
        }
        g.text(c + 3, r + 4, newUser ? "Первый запуск. Как вас зовут?" : passwordSet() ? "Пароль:" : "Пароля нет, Enter - войти", BLACK, GRAY, w - 6);
        char shown[80];
        if (newUser) scopy(shown, login_, sizeof(shown));
        else { int n = cpCount(login_), i = 0; for (; i < n && i < 60; ++i) shown[i] = '*'; shown[i] = 0; }
        if (blink_) scat(shown, "_", sizeof(shown));
        g.text(c + 3, r + 6, shown, WHITE, BLACK, w - 6);
        g.text(c + 3, r + 8, loginMsg_[0] ? loginMsg_ : "Enter - войти", loginMsg_[0] ? RED : DGRAY, GRAY, w - 6);
    }
};

TextUi g_ui;
bool g_on = false;
}

bool textModeOn() { return g_on; }

void textModeStart() {
    g_on = true;
    g_ui.start();
}

void textModeTick() { g_ui.tick(); }
bool textModeLoggedIn() { return g_ui.loggedIn(); }

// Уведомления системы в текстовом режиме: строкой внизу, а не всплывающим окном.
void textModeNote(const char* title, const char* text) { g_ui.note(title, text); }
}
