// ЫвакОС - открытые окна переживают перезагрузку и выход из системы. Раз в несколько секунд
// список окон пишется в ~/.ывак/сеанс/окна, если он изменился, поэтому возвращаются они и
// после выдернутого шнура. Формат в session_state.hpp.
#include "applist.hpp"
#include "fileutil.hpp"
#include "session_state.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../profile.hpp"

namespace yvak::desk {
namespace {
constexpr const char* DIR = "сеанс";
constexpr const char* FILE = "окна";
constexpr const char* TRYING = "пробую";      // есть - прошлое восстановление не дожило до конца
constexpr int TEXT_CAP = 48 * 1024, ITEM_CAP = 2048, MAX_WINS = 40;
constexpr u64 SAVE_EVERY_MS = 4000;
constexpr u64 SETTLE_MS = 20000;              // столько стол должен прожить, чтобы считаться целым
constexpr u64 LATE_MS = 60000;                // столько ждать окно, которое откроется само (WebKit)

// Разовые окна: возвращать их при каждом входе незачем.
constexpr const char* SKIP[] = { "update", "install", "whatsnew", "tour", "welcome", "demo", "pause", "shot", "osk",
                                 "touchcal", "touchdiag", "keydiag", "audiodiag", "claude" };

bool g_live = false;                          // вошли и всё вернули, можно записывать
u64 g_lastSave = 0, g_since = 0, g_hash = 0;
struct Late { bool waits = false; sess::Win win; } g_late[4];

bool enabled() { return cfgInt("session.restore", 1) != 0; }
bool skipped(const char* id) { for (const char* s : SKIP) if (!strcmp(s, id)) return true; return false; }
bool alive(const Window* w) { return wm::alive(w); }
u64 hashOf(const char* s, int n) { u64 h = 1469598103934665603ull; for (int i = 0; i < n; ++i) h = (h ^ (u8)s[i]) * 1099511628211ull; return h; }

int collect(char* text) {
    sess::Writer out(text, TEXT_CAP);
    char* item = (char*)allocBytes(ITEM_CAP);
    if (!item) return -1;
    const Window* act = wm::active();
    int n = 0;
    for (int i = 0; i < wm::count() && n < MAX_WINS; ++i) {
        Window* w = wm::at(i);
        if (w->dead || w->owner || w->appId < 0 || !(w->flags & WF_DECOR) || (w->flags & (WF_POPUP | WF_TRANSIENT | WF_MODAL | WF_SHELL))) continue;
        const AppInfo* a = appAt(w->appId);
        if (!a || skipped(a->id)) continue;
        Rect f = w->maximized || w->snapped ? w->restoreFrame : w->frame;
        sess::Win s;
        int k = 0;
        for (; a->id[k] && k < (int)sizeof(s.app) - 1; ++k) s.app[k] = a->id[k];
        s.app[k] = 0;
        s.desk = w->workspace; s.x = f.x; s.y = f.y; s.w = f.w; s.h = f.h;
        s.flags = (w->maximized ? sess::S_MAX : 0) | (w->minimized ? sess::S_MIN : 0) | (w == act ? sess::S_ACTIVE : 0);
        s.current = w->sessionCurrent();
        out.begin(s);
        for (int j = 0; j < 64; ++j) {
            item[0] = 0;
            if (!w->sessionItem(j, item, ITEM_CAP)) break;
            out.item(item);
        }
        out.end();
        ++n;
    }
    freeBytes(item);
    return out.length();
}

void save() {
    char* text = (char*)allocBytes(TEXT_CAP);
    if (!text) return;
    int n = collect(text);
    u64 h = n >= 0 ? hashOf(text, n) : g_hash;
    if (h != g_hash && writeAll(appDataDir(DIR), FILE, text, n)) g_hash = h;
    freeBytes(text);
}

void place(Window* w, const sess::Win& s) {
    if (s.w >= 80 && s.h >= 60 && (w->flags & WF_RESIZE)) {
        Rect a = wm::outputArea(s.x + s.w / 2, s.y + s.h / 2);          // монитора могло не стать
        int fw = imin(s.w, a.w), fh = imin(s.h, a.h);
        w->setFrame(Rect(iclamp(s.x, a.x, a.right() - fw), iclamp(s.y, a.y, a.bottom() - fh), fw, fh));
        w->onResize();
    } else w->moveTo(s.x, s.y);
    if (s.flags & sess::S_MAX && !w->maximized) wm::toggleMaximize(w);
    if (s.desk != w->workspace) wm::moveToWorkspace(w, s.desk);
    if (s.flags & sess::S_MIN) wm::minimize(w);
}

// Файл или папка могли исчезнуть, адреса сайтов проверять не надо.
bool stillThere(const char* item) { return item[0] != '/' || fs::lookup(item, nullptr); }

void restoreAll(const char* text, int len) {
    char* item = (char*)allocBytes(ITEM_CAP);
    if (!item) return;
    sess::Reader in(text, len);
    sess::Win s;
    Window* top = nullptr;
    int opened = 0, late = 0;
    while (opened < MAX_WINS && in.window(s)) {
        const AppInfo* a = findApp(s.app);
        if (!a || skipped(s.app)) continue;
        bool had = false, have = false;
        while (!have && in.item(item, ITEM_CAP)) { had = true; have = stillThere(item); }
        if (had && !have) continue;
        Window* w = launch(s.app, have ? item : nullptr);
        ++opened;
        if (!w) {
            if (late < 4) { g_late[late].win = s; g_late[late++].waits = true; }
            // Вкладки такому окну не передать, оставшиеся открываются своими окнами.
            continue;
        }
        while (in.item(item, ITEM_CAP)) if (stillThere(item)) w->sessionOpen(item);
        w->sessionSelect(s.current);
        place(w, s);
        if (s.flags & sess::S_ACTIVE) top = w;
    }
    freeBytes(item);
    if (top && !top->minimized) { wm::setWorkspace(top->workspace); wm::focus(top); }
    if (opened) klog::f("сеанс: возвращено окон %d\n", opened);
}

// Окно WebKit появляется, когда его программа поднимется: дождаться и поставить на место.
void placeLate() {
    for (Late& l : g_late) {
        if (!l.waits) continue;
        for (int i = 0; i < wm::count(); ++i) {
            Window* w = wm::at(i);
            if (w->dead || w->appId < 0 || strcmp(appAt(w->appId)->id, l.win.app)) continue;
            place(w, l.win);
            l.waits = false;
            break;
        }
    }
}
}

void sessionRestore() {
    g_live = true;
    g_since = g_lastSave = wm::nowMs();
    g_hash = 0;
    for (Late& l : g_late) l.waits = false;
    int shell = profile::info().shell;
    if (!enabled() || (shell != profile::SHELL_DESKTOP && shell != profile::SHELL_BOARD)) return;
    fs::Node* dir = appDataDir(DIR);
    if (fs::Node* bad = fs::find(dir, TRYING)) {
        fs::remove(bad);
        notify("Прошлые окна не открыты", "В тот раз система не пережила их открытие. Они откроются после следующего входа.", "history", N_WARN);
        return;
    }
    fs::Node* f = fs::find(dir, FILE);
    int len = 0;
    char* text = f ? readAll(f, &len) : nullptr;
    if (!text) return;
    if (len > 0) {
        writeAll(dir, TRYING, "1", 1);
        restoreAll(text, len);
    }
    freeBytes(text);
}

void sessionTick() {
    if (!g_live) return;
    u64 now = wm::nowMs();
    if (now - g_since < LATE_MS) placeLate();
    if (now - g_lastSave < SAVE_EVERY_MS) return;
    g_lastSave = now;
    if (now - g_since > SETTLE_MS) if (fs::Node* t = fs::find(appDataDir(DIR), TRYING)) fs::remove(t);
    // Пока ждём окно WebKit, список неполон: записать его сейчас - значит забыть браузер.
    for (const Late& l : g_late) if (l.waits && now - g_since < LATE_MS) return;
    if (enabled()) save();
}

// Перед выключением и выходом: дальше окна закрываются уже не человеком.
void sessionEnd() {
    if (g_live && enabled()) save();
    if (g_live) if (fs::Node* t = fs::find(appDataDir(DIR), TRYING)) fs::remove(t);
    g_live = false;
}
}
