// ЫвакОС - окна программ Linux на рабочем столе (WebKit через ywpe и всё, что пишет в
// /dev/yvak/window). Раз в такт: заводим окна, о которых попросили, перерисовываем те,
// где пришёл новый кадр, закрываем те, чью программу закрыли. Ввод уходит в очередь
// событий окна (yw_event, клавиши - как keysym XKB).
// Окно с флагом YW_CHROME - браузер: панель с кнопками и строкой адреса рисуем мы.
#include "applist.hpp"
#include "desk.hpp"
#include "fileutil.hpp"
#include "lxbar.hpp"
#include "../framebuffer.hpp"
#include "../lx/window.hpp"
#include "../lx/lx.hpp"
#include "../fs/ramfs.hpp"
#include "../fs/mount.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/touch.hpp"
#include "../cpu/pit.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../ui/launchfx.hpp"
#include "../fs/linuxpack.hpp"
#include "../fs/writeback.hpp"
#include "../lx/store.hpp"
#include "../ui/locale.hpp"

namespace lfx = yvak::ui::launchfx;

namespace yvak::desk {
namespace {
using lx::LxWin;
constexpr u32 MOD_CTRL = 1, MOD_SHIFT = 2, MOD_ALT = 4, MOD_META = 8;
constexpr u32 PTR_BTN1 = 1u << 20, PTR_BTN2 = 1u << 21, PTR_BTN3 = 1u << 22;
constexpr int TB = lxbar::HEIGHT;    // высота панели браузера, точки
constexpr int URL_CAP = 1024;

u32 nowMs() { u64 hz = pit::hz() ? pit::hz() : 1000; return (u32)(pit::ticks() * 1000 / hz); }

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

// Запуски программ Linux со стола. Пока окна нет, у курсора прыгает иконка; открывшееся
// окно по метке процесса узнаёт своё приложение, и панель кладёт его к закреплённой иконке,
// а не второй рядом. Известные метки помнятся дальше: второе окно той же программы тоже своё.
lfx::Table g_launches;
constexpr int KNOWN = 16;
lfx::Pending g_known[KNOWN] = {};
int g_knownNext = 0;

const lfx::Pending* knownLaunch(u32 tag) {
    for (const auto& k : g_known) if (tag && k.tag == tag) return &k;
    return nullptr;
}

// Сразу после spawn: метка процессу и иконка у курсора.
void beginLaunch(int pid, int app, const char* icon) {
    u32 tag = g_launches.add(app, icon, wm::nowMs());
    lx::setLaunchTag(pid, tag);
    wm::startLaunchFeedback(icon);
}

void pruneLaunches() {
    g_launches.prune(wm::nowMs(), [](u32 tag) { return lx::launchTagAlive(tag); });
}

u32 wpeMods(u8 m) {
    return (m & keyboard::M_CTRL ? MOD_CTRL : 0) | (m & keyboard::M_SHIFT ? MOD_SHIFT : 0) |
           (m & keyboard::M_ALT ? MOD_ALT : 0) | (m & keyboard::M_SUPER ? MOD_META : 0);
}

u32 keysym(const KeyEvent& e) {
    using namespace keyboard;
    switch (e.key) {
        case K_ESC: return 0xff1b; case K_ENTER: return 0xff0d; case K_TAB: return 0xff09;
        case K_BACKSPACE: return 0xff08; case K_DELETE: return 0xffff; case K_INSERT: return 0xff63;
        case K_LEFT: return 0xff51; case K_UP: return 0xff52; case K_RIGHT: return 0xff53; case K_DOWN: return 0xff54;
        case K_HOME: return 0xff50; case K_END: return 0xff57; case K_PGUP: return 0xff55; case K_PGDN: return 0xff56;
        case K_MENU: return 0xff67;
        default: break;
    }
    if (e.key >= K_F1 && e.key <= K_F12) return 0xffbe + (e.key - K_F1);
    u32 cp = e.cp;
    if (!cp && e.key > 0 && e.key < 0x100) cp = e.key;      // Ctrl+буква: символа нет, есть клавиша
    if (!cp) return 0;
    return cp < 0x100 ? cp : 0x01000000u | cp;
}

int utf8Put(u32 cp, char* o) {
    if (cp < 0x80) { o[0] = (char)cp; return 1; }
    if (cp < 0x800) { o[0] = (char)(0xC0 | (cp >> 6)); o[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) { o[0] = (char)(0xE0 | (cp >> 12)); o[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[2] = (char)(0x80 | (cp & 0x3F)); return 3; }
    o[0] = (char)(0xF0 | (cp >> 18)); o[1] = (char)(0x80 | ((cp >> 12) & 0x3F)); o[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

// Выпадающий список страницы (<select>). Рисует его ЫвакОС: WebKit только присылает пункты.
class OptionPopup : public Window {
public:
    static constexpr int ROW_H = 32, PAD = 6, MAX_ROWS = 12, MAX_ITEMS = 1024;
    OptionPopup(LxWin* win, char* text, OptionPopup** slot)
        : Window("", 200, 100, WF_POPUP | WF_TOPMOST | WF_TRANSIENT | WF_NOTASKBAR | WF_MENU), w_(win), text_(text), slot_(slot) {
        for (char* s = text_; *s && n_ < MAX_ITEMS;) {
            char* line = s;
            while (*s && *s != '\n') ++s;
            if (*s) *s++ = 0;
            flags_[n_] = (u8)(line[0] - '@');
            item_[n_] = line[0] ? line + 1 : line;
            if (flags_[n_] & YW_OPT_SELECTED) hover_ = n_;
            ++n_;
        }
        *slot_ = this;
    }
    ~OptionPopup() override {
        if (slot_) *slot_ = nullptr;
        answer(YW_OPT_NONE);
        freeBytes(text_);
    }
    // Страница сама убрала список или окно закрылось: отвечать уже некому.
    void drop() { w_ = nullptr; slot_ = nullptr; destroy(); }

    void place(Rect field) {
        int w = field.w;
        for (int i = 0; i < n_; ++i) w = imax(w, textWidth(fonts().body, item_[i]) + 64);
        Rect wa = wm::outputArea(field.x, field.y);
        w = imin(w, wa.w - 16);
        rows_ = iclamp(n_, 1, MAX_ROWS);
        rows_ = imin(rows_, imax(3, (wa.h - 16) / ROW_H - 1));
        int h = rows_ * ROW_H + PAD * 2, y = field.bottom() + 2;
        if (y + h > wa.bottom() - 4) y = imax(wa.y + 4, field.y - 2 - h);
        frame = Rect(iclamp(field.x, wa.x + 4, imax(wa.x + 4, wa.right() - 4 - w)), y, w, h);
        radius = RADIUS;
        top_ = iclamp(hover_ - rows_ / 2, 0, imax(0, n_ - rows_));
    }

    void paint(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int right = clientW() - PAD - (n_ > rows_ ? 10 : 0);
        for (int k = 0; k < rows_ && top_ + k < n_; ++k) {
            int i = top_ + k;
            Rect r(PAD, PAD + k * ROW_H, right - PAD, ROW_H);
            bool group = flags_[i] & YW_OPT_GROUP, off = flags_[i] & YW_OPT_DISABLED, hot = i == hover_ && usable(i);
            if (hot) p.fillRound(r, RADIUS_S, t.accent);
            if (flags_[i] & YW_OPT_SELECTED) p.icon("check", 16, r.x + 8, r.y + 8, hot ? t.onAccent : t.accent);
            int x = r.x + (group ? 10 : flags_[i] & YW_OPT_CHILD ? 42 : 32);
            p.textIn(Rect(x, r.y, r.right() - x - 6, r.h), item_[i], group ? F.small : F.body,
                     group || off ? t.textDim : hot ? t.onAccent : t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }
        if (n_ <= rows_) return;
        int track = rows_ * ROW_H, bar = imax(24, track * rows_ / n_);
        p.fillRound(Rect(clientW() - PAD - 5, PAD + (track - bar) * top_ / (n_ - rows_), 5, bar), 2, t.textFaint);
    }

    void onMouse(const MouseEvent& e) override {
        if (e.type == MOUSE_WHEEL) { scrollTo(top_ - e.wheel * 3); return; }
        int i = e.y < PAD ? -1 : top_ + (e.y - PAD) / ROW_H;
        if (e.y >= PAD + rows_ * ROW_H || i >= n_) i = -1;
        if (e.type == MOUSE_MOVE && i >= 0 && i != hover_ && usable(i)) { hover_ = i; invalidate(); }
        if (e.type == MOUSE_UP && e.button == BTN_LEFT && i >= 0 && usable(i)) choose(i);
    }

    bool onKey(const KeyEvent& e) override {
        if (!e.down) return true;
        if (e.key == keyboard::K_ESC) { destroy(); return true; }
        if (e.key == keyboard::K_ENTER) { if (hover_ >= 0 && usable(hover_)) choose(hover_); return true; }
        int d = e.key == keyboard::K_UP ? -1 : e.key == keyboard::K_DOWN ? 1 : 0;
        if (!d) return true;
        for (int i = hover_ + d; i >= 0 && i < n_; i += d) {
            if (!usable(i)) continue;
            hover_ = i;
            if (i < top_) top_ = i;
            if (i >= top_ + rows_) top_ = i - rows_ + 1;
            invalidate();
            break;
        }
        return true;
    }

private:
    LxWin* w_;
    char* text_;
    OptionPopup** slot_;
    const char* item_[MAX_ITEMS];
    u8 flags_[MAX_ITEMS];
    int n_ = 0, rows_ = 1, top_ = 0, hover_ = -1;

    bool usable(int i) const { return !(flags_[i] & (YW_OPT_GROUP | YW_OPT_DISABLED)); }
    void scrollTo(int v) {
        v = iclamp(v, 0, imax(0, n_ - rows_));
        if (v != top_) { top_ = v; invalidate(); }
    }
    void choose(int i) { answer((u32)i); destroy(); }
    void answer(u32 key) {
        if (!w_) return;
        yw_event e{};
        e.type = YW_EV_OPTION; e.key = key; e.time = nowMs();
        lx::lxWindowEvent(w_, e);
        w_ = nullptr;
    }
};

class LxWindow : public Window {
public:
    LxWin* w;
    bool chrome;
    u32 shownFrame = 0, shownTitle = 0, shownUrl = 0, shownState = 0, shownCursor = 0, shownReq = 0;
    int lastW = 0, lastH = 0;
    char url[URL_CAP] = {};
    char edit[URL_CAP] = {};
    int editLen = 0;
    bool editing = false, editFresh = false;
    bool caretShown = true;          // мигающий курсор строки адреса сейчас виден
    u64 caretFrom = 0;               // с какого времени он мигает (последняя правка)
    u32 state = 0, progress = 0;
    int hover = lxbar::H_NONE;       // что под мышью в панели (lxbar::Hit)
    lxbar::Tab tabs[YW_MAX_TABS] = {};
    int tabCount = 0, tabActive = 0;
    u32 shownTabs = 0;
    bool marked = false;             // текущий адрес в закладках
    char remembered[URL_CAP] = {};   // что последним записали в журнал
    // Полный экран: окно на весь свой монитор, без рамки и без панели браузера.
    bool full = false, pageFull = false; // pageFull - попросила сама страница (видео)
    u32 shownFull = 0;
    Rect savedFrame;
    u32 savedFlags = 0;
    int savedRadius = 0;
    // Пальцы: на странице - касаниями в WebKit (прокрутка, масштаб щипком), в панели - нажатием.
    struct Finger { u32 key; bool page; bool sent; int x, y; };
    Finger fingers[10];
    int nfingers = 0;
    bool pinch = false;              // два пальца на странице: масштаб, касания в страницу не идут
    int pinchDist0 = 1;

    LxWindow(LxWin* lw, int cw, int ch, bool withChrome)
        : Window("Интернет", cw, ch + (withChrome ? TB : 0), WF_NORMAL), w(lw), chrome(withChrome) {
        setIcon("app-browser");
        solidBg = true;
        setTimer(16);
        minW = withChrome ? 560 : 320; minH = withChrome ? TB + 320 : 240;
        placeKey = withChrome ? "Ындекс-WK" : "Окно Linux";
        if (chrome) { editing = true; editFresh = true; kickCaret(); }
    }

    OptionPopup* options = nullptr;
    u32 shownOpt = 0;
    void showOptions() {
        if (options) options->drop();
        char* text = nullptr;
        Rect field;
        {
            Guard g(w->lk);
            shownOpt = w->optSeq;
            if (!w->optLen) return;
            text = (char*)allocBytes(w->optLen + 1);
            if (!text) return;
            memcpy(text, w->opt, w->optLen + 1);
            field = Rect((int)(w->optPos & 0xFFFF), (int)(w->optPos >> 16), (int)(w->optSize & 0xFFFF), (int)(w->optSize >> 16));
        }
        int s = scale();
        Point o = toScreen(field.x / s, field.y / s + top());
        auto* m = new OptionPopup(w, text, &options);
        m->place(Rect(o.x, o.y, field.w / s, field.h / s));
        wm::add(m, true);
    }

    ~LxWindow() override {
        if (options) options->drop();
        if (wm::touchGrab() == this) wm::setTouchGrab(nullptr);
    }

    int top() const { return chrome && !full ? TB : 0; }

    void setFullscreen(bool on) {
        if (on == full) return;
        full = on;
        if (on) {
            savedFrame = frame; savedFlags = flags; savedRadius = radius;
            Rect a = wm::outputArea(frame.x + frame.w / 2, frame.y + frame.h / 2);
            flags = (flags & ~(WF_DECOR | WF_RESIZE)) | WF_TOPMOST | WF_NOSHADOW;
            radius = 0;
            setFrame(a);
            wm::raise(this);
        } else {
            flags = savedFlags; radius = savedRadius;
            setFrame(savedFrame);
            // Вышли окном (F11, Esc), а страница ещё думает, что она во весь экран.
            if (pageFull) sendSimple(YW_EV_LEAVE_FULLSCREEN);
            pageFull = false;
        }
        wm::damageAll();
        invalidate();
        sendSize();
    }

    void contactToClient(const touch::Contact& c, int& x, int& y) {
        u16 tx = c.x, ty = c.y;
        touch::apply(tx, ty);
        Point o = toScreen(0, 0);           // clientRect() - от рамки окна, нужно от экрана
        x = (int)((i64)tx * (wm::screenW() - 1) / 65535) - o.x;
        y = (int)((i64)ty * (wm::screenH() - 1) / 65535) - o.y;
    }

    void sendZoom(u32 kind, int factor = 1000) {
        yw_event e{};
        e.type = YW_EV_ZOOM; e.key = kind; e.x = factor;
        send(e);
    }

    // Расстояние между двумя пальцами страницы (без корня: хватает отношения квадратов).
    int pageSpan() {
        Finger* a = nullptr; Finger* b = nullptr;
        for (int i = 0; i < nfingers; ++i) if (fingers[i].page) { if (!a) a = &fingers[i]; else if (!b) b = &fingers[i]; }
        if (!a || !b) return 0;
        int dx = a->x - b->x, dy = a->y - b->y;
        int d = 1;
        while (d * d < dx * dx + dy * dy) d *= 2;                       // грубо сверху...
        for (int step = d / 2; step > 0; step /= 2) if ((d - step) * (d - step) >= dx * dx + dy * dy) d -= step;
        return d > 0 ? d : 1;                                          // ...и вниз до целого корня
    }

    int pageFingers() { int n = 0; for (int i = 0; i < nfingers; ++i) if (fingers[i].page) ++n; return n; }

    Finger* finger(u32 key) { for (int i = 0; i < nfingers; ++i) if (fingers[i].key == key) return &fingers[i]; return nullptr; }

    void sendTouch(u32 id, int x, int y, u32 kind) {
        yw_event e{};
        e.type = YW_EV_TOUCH; e.key = id; e.pressed = kind;
        e.x = x * scale(); e.y = (y - top()) * scale();
        send(e);
    }

    // Окно в фокусе забирает касания себе (как Доска); не в фокусе - отдаёт, пусть будут мышью.
    void touchTick() {
        if (!touch::present()) return;
        if (!focused()) {
            if (wm::touchGrab() == this) wm::setTouchGrab(nullptr);
            nfingers = 0;
            return;
        }
        if (wm::touchGrab() != this) {
            touch::wantContacts();
            touch::Contact junk;
            while (touch::pollContact(junk)) {}
            wm::setTouchGrab(this);
            nfingers = 0;
        }
        touch::Contact c;
        for (int guard = 0; guard < 256 && touch::pollContact(c); ++guard) {
            u32 key = ((u32)c.dev << 8) | c.id;
            int x, y;
            contactToClient(c, x, y);
            Finger* f = finger(key);
            if (!f) {
                if (!c.down || x < 0 || y < 0 || x >= clientW() || y >= clientH() || nfingers >= 10) continue;
                f = &fingers[nfingers++];
                f->key = key; f->page = !chrome || y >= top(); f->sent = false; f->x = x; f->y = y;
                if (!f->page) continue;
                if (editing) { editing = false; invalidate(barRect()); }
                if (pageFingers() == 2 && !pinch) {
                    // Второй палец: прокрутку первым заканчиваем, дальше - масштаб.
                    for (int i = 0; i < nfingers; ++i)
                        if (fingers[i].sent) { sendTouch(fingers[i].key, fingers[i].x, fingers[i].y, YW_TOUCH_UP); fingers[i].sent = false; }
                    pinch = true;
                    pinchDist0 = pageSpan();
                    sendZoom(YW_ZOOM_BEGIN);
                } else if (!pinch) {
                    sendTouch(key, x, y, YW_TOUCH_DOWN);
                    f->sent = true;
                }
                continue;
            }
            if (c.down) {
                f->x = x; f->y = y;
                if (f->sent) sendTouch(key, x, y, YW_TOUCH_MOVE);
                else if (pinch && f->page && pageFingers() >= 2) sendZoom(YW_ZOOM_UPDATE, pageSpan() * 1000 / (pinchDist0 > 0 ? pinchDist0 : 1));
                continue;
            }
            if (f->sent) sendTouch(key, f->x, f->y, YW_TOUCH_UP);
            else if (f->page) { if (pageFingers() <= 1) pinch = false; }
            else {
                // Палец в панели: нажатие там, где опустили.
                MouseEvent m{};
                m.type = MOUSE_DOWN; m.button = BTN_LEFT; m.buttons = BTN_LEFT; m.x = f->x; m.y = f->y; m.clicks = 1;
                chromeMouse(m);
                if (editing) wm::textFocused();          // экранная клавиатура для строки адреса
            }
            *f = fingers[--nfingers];
        }
    }
    // Масштаб экрана, а не surf.scale: при первом sendSize поверхность окна ещё временная
    // (scale 1), программа получала размер в точках, а кадр рисовался в пикселях - в
    // четверть окна на 200%.
    int scale() const { return fb::uiScale() > 0 ? fb::uiScale() : 1; }
    void send(yw_event e) { if (w) { e.time = nowMs(); lx::lxWindowEvent(w, e); } }
    void sendSimple(u32 type) { yw_event e{}; e.type = type; send(e); }

    void sendSize() {
        int pw = clientW() * scale(), ph = (clientH() - top()) * scale();
        if (ph < 1) ph = 1;
        if (pw == lastW && ph == lastH) return;
        lastW = pw; lastH = ph;
        yw_event e{}; e.type = YW_EV_RESIZE; e.x = pw; e.y = ph;
        send(e);
    }

    void navigate(const char* text) {
        if (!w || !*text) return;
        lx::lxWindowText(w, YW_EV_NAVIGATE, text);
        editing = false;
    }

    Color background() const override { return chrome ? theme().window : 0xFFFFFFFF; }

    Rect barRect() const { return Rect(0, 0, clientW(), TB); }

    void paintChrome(Painter& p) {
        lxbar::Model m;
        for (int i = 0; i < tabCount; ++i) m.tabs[i] = tabs[i];
        m.count = tabCount; m.active = tabActive;
        if (!tabCount) { m.count = 1; scopy(m.tabs[0].title, title, sizeof(m.tabs[0].title)); m.tabs[0].flags = 0; }
        m.url = url; m.edit = edit; m.editing = editing; m.editFresh = editFresh; m.caret = caretShown;
        m.marked = marked; m.state = state; m.progress = progress; m.hover = hover;
        lxbar::paint(p, m, clientW());
    }

    void paint(Painter& p) override {
        if (chrome) paintChrome(p);
        if (!w) return;
        Guard g(w->lk);
        if (!w->px) {
            // Кадра ещё нет: ровный фон, а не чёрная дыра.
            p.fill(Rect(0, top(), clientW(), clientH() - top()), background());
            shownFrame = w->frameSeq;
            return;
        }
        Surface s;
        s.px = w->px; s.w = (int)w->pw; s.h = (int)w->ph; s.stride = (int)w->pw; s.scale = scale();
        p.blitPixels(s, 0, top() * scale());
        if (shownFrame != w->frameSeq) ++rateShown;
        shownFrame = w->frameSeq;
    }

    void onResize() override { sendSize(); invalidate(); }

    // Программа просит другой размер (её окно не ужимается меньше своего минимума):
    // подстроить окно, но не больше экрана.
    void fitRequest() {
        if (maximized) return;
        int s = fb::uiScale() > 0 ? fb::uiScale() : 1;
        int cw = (int)w->reqW / s, ch = (int)w->reqH / s + top();
        int mw = wm::screenW() - 16, mh = wm::screenH() - 64;
        setClientSize(cw < mw ? cw : mw, ch < mh ? ch : mh);
        Rect f = frame;
        if (f.x + f.w > wm::screenW()) f.x = wm::screenW() - f.w > 0 ? wm::screenW() - f.w : 0;
        if (f.y + f.h > wm::screenH() - 48) f.y = wm::screenH() - 48 - f.h > 0 ? wm::screenH() - 48 - f.h : 0;
        moveTo(f.x, f.y);
    }

    // Курсор строки адреса: виден сразу после нажатия, дальше мигает, без фокуса окна не виден.
    void kickCaret() { caretFrom = wm::nowMs(); caretShown = true; }
    void tickCaret() {
        bool vis = chrome && editing && focused() && lfx::caretVisible(wm::nowMs() - caretFrom);
        if (vis != caretShown) { caretShown = vis; invalidate(barRect()); }
    }

    // Сколько кадров программа прислала и сколько из них дошло до экрана. Только пока картинка
    // движется и не больше RATE_LINES строк на окно: этого хватает, чтобы разобрать жалобу на видео.
    static constexpr u64 RATE_MS = 5000;
    static constexpr u32 RATE_MIN = 40;
    static constexpr int RATE_LINES = 6;
    u64 rateAt = 0;
    u32 rateSeq = 0, rateShown = 0;
    int rateLines = 0;
    void rateTick() {
        u64 now = wm::nowMs();
        if (rateAt && now - rateAt < RATE_MS) return;
        u32 came = w->frameSeq - rateSeq;
        if (rateAt && came >= RATE_MIN && rateLines < RATE_LINES) {
            ++rateLines;
            klog::f("окно %ux%u: за 5 с пришло кадров %u, показано %u\n", w->pw, w->ph, came, rateShown);
        }
        rateAt = now; rateSeq = w->frameSeq; rateShown = 0;
    }

    void onTimer() override {
        tickCaret();
        if (!w) return;
        rateTick();
        touchTick();
        if (w->frameSeq != shownFrame) invalidate();
        if (w->optSeq != shownOpt) showOptions();
        if (w->cursor != shownCursor) { shownCursor = w->cursor; wm::refreshCursor(this); }
        if (w->reqSeq != shownReq) { shownReq = w->reqSeq; if (!full) fitRequest(); }
        if (w->fullSeq != shownFull) {
            shownFull = w->fullSeq;
            bool on = w->fullscreen != 0;
            pageFull = on;
            if (on) setFullscreen(true);
            else { pageFull = false; setFullscreen(false); }
        }
        if (w->titleSeq != shownTitle) {
            char t[96];
            { Guard g(w->lk); scopy(t, w->title, sizeof(t)); shownTitle = w->titleSeq; }
            // У браузера в заголовке имя программы, как у всех: "Страница - Ындекс-WK".
            if (chrome) {
                char full[128];
                if (t[0]) { scopy(full, t, sizeof(full)); int n = (int)strlen(full); scopy(full + n, " - Ындекс-WK", (int)sizeof(full) - n); }
                else scopy(full, "Ындекс-WK", sizeof(full));
                setTitle(full);
            } else setTitle(t[0] ? t : "Интернет");
        }
        if (chrome && (w->urlSeq != shownUrl || w->stateSeq != shownState)) {
            {
                Guard g(w->lk);
                scopy(url, w->url, sizeof(url));
                state = w->state; progress = w->progress;
                shownUrl = w->urlSeq; shownState = w->stateSeq;
            }
            if (!strcmp(url, "about:blank")) url[0] = 0;
            marked = url[0] && browserMarked(url);
            invalidate(barRect());
        }
        if (chrome && w->tabSeq != shownTabs) {
            Guard g(w->lk);
            tabCount = w->tabCount; tabActive = w->tabActive; shownTabs = w->tabSeq;
            for (int i = 0; i < tabCount; ++i) { scopy(tabs[i].title, w->tabs[i].title, sizeof(tabs[i].title)); tabs[i].flags = w->tabs[i].flags; }
            invalidate(barRect());
        }
        rememberPage();
    }

    bool sessionItem(int i, char* out, int cap) override { if (i || !chrome || !url[0]) return false; scopy(out, url, cap); return true; }
    // Журнал общий со старым Ындексом: страница попадает туда, когда догрузилась.
    void rememberPage() {
        if (!chrome || (state & YW_ST_LOADING) || !url[0] || !strcmp(url, remembered)) return;
        scopy(remembered, url, sizeof(remembered));
        browserRemember(url, title);
    }

    void sendTab(u32 action, int index = 0) {
        yw_event e{};
        e.type = YW_EV_TAB; e.key = action; e.x = index;
        send(e);
    }

    void goHome() {
        char home[URL_CAP];
        browserHomeUrl(home, sizeof(home));
        navigate(home);
    }

    void openMenu() {
        enum { M_NEWTAB = 1, M_HOME, M_HISTORY, M_DOWNLOADS, M_SETTINGS, M_MARK, M_CLOSETAB };
        static const MenuItem ITEMS[] = {
            { "Новая вкладка", "plus", "Ctrl+T", M_NEWTAB, false, false },
            { "Главная", "house", "Alt+Home", M_HOME, false, false },
            { "Журнал", "history", "Ctrl+H", M_HISTORY, false, false },
            { "Загрузки", "download", "", M_DOWNLOADS, false, false },
            { "В закладки", "star", "Ctrl+D", M_MARK, false, false },
            { "Настройки Ындекса", "settings", "", M_SETTINGS, false, false },
            { "Закрыть вкладку", "x", "Ctrl+W", M_CLOSETAB, false, false },
        };
        Rect u = lxbar::urlRect(clientW());
        Point o = toScreen(clientW() - 8, u.bottom() + 6);
        Window* self = this;
        showMenu(this, o.x - 240, o.y, ITEMS, sizeof(ITEMS) / sizeof(ITEMS[0]), [self](int id) {
            auto* me = static_cast<LxWindow*>(self);
            switch (id) {
                case M_NEWTAB: me->sendTab(YW_TAB_NEW); break;
                case M_HOME: me->goHome(); break;
                case M_HISTORY: me->navigate("yvak://history"); break;
                case M_DOWNLOADS: me->navigate("yvak://downloads"); break;
                case M_SETTINGS: me->navigate("yvak://settings"); break;
                case M_MARK: me->toggleMark(); break;
                case M_CLOSETAB: me->sendTab(YW_TAB_CLOSE, me->tabActive); break;
            }
        }, 240);
    }

    void toggleMark() {
        if (!url[0] || !strncmp(url, "yvak://", 7)) return;
        browserToggleMark(url, title);
        marked = browserMarked(url);
        invalidate(barRect());
    }

    void startEdit() {
        editing = true; editFresh = true;
        kickCaret();
        scopy(edit, url, sizeof(edit));
        editLen = (int)strlen(edit);
        invalidate(barRect());
    }

    lxbar::Model hitModel() const {
        lxbar::Model m;
        m.count = tabCount ? tabCount : 1; m.active = tabActive; m.editing = editing;
        return m;
    }

    void chromeMouse(const MouseEvent& m) {
        int h = lxbar::hit(hitModel(), clientW(), m.x, m.y);
        if (h != hover) { hover = h; invalidate(barRect()); }
        bool middle = m.type == MOUSE_DOWN && m.button == BTN_MIDDLE;
        if (middle && (lxbar::isTab(h) || lxbar::isTabClose(h))) { sendTab(YW_TAB_CLOSE, lxbar::tabOf(h)); return; }
        if (m.type != MOUSE_DOWN || m.button != BTN_LEFT) return;
        if (h != lxbar::H_URL && editing) { editing = false; invalidate(barRect()); }
        if (lxbar::isTabClose(h)) sendTab(YW_TAB_CLOSE, lxbar::tabOf(h));
        else if (lxbar::isTab(h)) { if (lxbar::tabOf(h) != tabActive) sendTab(YW_TAB_SELECT, lxbar::tabOf(h)); }
        else switch (h) {
            case lxbar::H_LOGO: case lxbar::H_HOME: goHome(); break;
            case lxbar::H_NEWTAB: sendTab(YW_TAB_NEW); break;
            case lxbar::H_BACK: if (state & YW_ST_BACK) { sendSimple(YW_EV_BACK); } break;
            case lxbar::H_FORWARD: if (state & YW_ST_FORWARD) { sendSimple(YW_EV_FORWARD); } break;
            case lxbar::H_RELOAD: sendSimple((state & YW_ST_LOADING) ? YW_EV_STOP : YW_EV_RELOAD); break;
            case lxbar::H_STAR: toggleMark(); break;
            case lxbar::H_MENU: openMenu(); break;
            case lxbar::H_URL: if (!editing) startEdit(); break;
            default: break;
        }
    }

    void onMouse(const MouseEvent& m) override {
        if (chrome && m.y < TB && m.type != MOUSE_WHEEL) { chromeMouse(m); return; }
        if (hover != lxbar::H_NONE) { hover = lxbar::H_NONE; invalidate(barRect()); }
        if (m.type == MOUSE_DOWN && editing) { editing = false; invalidate(barRect()); }
        int s = scale();
        yw_event e{};
        e.x = m.x * s; e.y = (m.y - top()) * s;
        u32 held = (m.buttons & BTN_LEFT ? PTR_BTN1 : 0) | (m.buttons & BTN_RIGHT ? PTR_BTN2 : 0) | (m.buttons & BTN_MIDDLE ? PTR_BTN3 : 0);
        e.mods = wpeMods(m.mods) | held;
        switch (m.type) {
            case MOUSE_MOVE: e.type = YW_EV_MOTION; break;
            case MOUSE_DOWN: case MOUSE_UP:
                e.type = YW_EV_BUTTON;
                e.key = m.button == BTN_LEFT ? 1 : m.button == BTN_RIGHT ? 3 : 2;
                e.pressed = m.type == MOUSE_DOWN;
                break;
            case MOUSE_WHEEL:
                if (m.mods & keyboard::M_CTRL) { sendZoom(m.wheel > 0 ? YW_ZOOM_IN : YW_ZOOM_OUT); return; }
                e.type = YW_EV_WHEEL; e.dy = m.wheel; break;
            default: return;
        }
        send(e);
    }

    bool editKey(const KeyEvent& k) {
        using namespace keyboard;
        kickCaret();
        bool ctrl = k.mods & M_CTRL;
        if (k.key == K_ENTER) { edit[editLen] = 0; navigate(edit); invalidate(barRect()); return true; }
        if (k.key == K_ESC) { editing = false; invalidate(barRect()); return true; }
        if (ctrl && (k.key == 'a' || k.cp == 'a')) { editFresh = true; invalidate(barRect()); return true; }
        if (k.key == K_BACKSPACE) {
            if (editFresh) { editLen = 0; editFresh = false; }
            else if (editLen) { do { --editLen; } while (editLen && ((u8)edit[editLen] & 0xC0) == 0x80); }
            edit[editLen] = 0;
            invalidate(barRect());
            return true;
        }
        if (k.cp >= ' ' && !ctrl) {
            if (editFresh) { editLen = 0; editFresh = false; }
            char b[4]; int n = utf8Put(k.cp, b);
            if (editLen + n < URL_CAP - 1) { memcpy(edit + editLen, b, (u64)n); editLen += n; edit[editLen] = 0; }
            invalidate(barRect());
            return true;
        }
        if (k.key == K_LEFT || k.key == K_RIGHT || k.key == K_HOME || k.key == K_END) { editFresh = false; invalidate(barRect()); return true; }
        return true;     // остальное в строке адреса не нужно странице
    }

    bool onKey(const KeyEvent& k) override {
        using namespace keyboard;
        // Окну приходят и нажатия, и отпускания: строке адреса и сочетаниям нужны только нажатия.
        if (k.down && k.key == K_F11 && w) { setFullscreen(!full); return true; }
        // Esc страницы во весь экран обрабатывает сама страница (выйдет через YW_FULLSCREEN 0).
        if (k.down && k.key == K_ESC && full && !pageFull) { setFullscreen(false); return true; }
        bool ctrl = k.mods & M_CTRL, alt = k.mods & M_ALT;
        // Вкладками управляют и тогда, когда курсор стоит в строке адреса.
        if (chrome && editing && k.down && ctrl && (k.key == K_TAB || k.key == 't' || k.cp == 't' || k.key == 'w' || k.cp == 'w')) {
            editing = false;
            invalidate(barRect());
        }
        if (chrome && editing) return k.down ? editKey(k) : true;
        if (chrome && k.down) {
            if ((ctrl && (k.key == 'l' || k.cp == 'l')) || k.key == K_F6) { startEdit(); return true; }
            if (k.key == K_F5 || (ctrl && (k.key == 'r' || k.cp == 'r'))) { sendSimple(YW_EV_RELOAD); return true; }
            if (alt && k.key == K_LEFT) { sendSimple(YW_EV_BACK); return true; }
            if (alt && k.key == K_RIGHT) { sendSimple(YW_EV_FORWARD); return true; }
            if (ctrl && (k.cp == '=' || k.cp == '+' || k.key == '=')) { sendZoom(YW_ZOOM_IN); return true; }
            if (ctrl && (k.cp == '-' || k.key == '-')) { sendZoom(YW_ZOOM_OUT); return true; }
            if (ctrl && (k.cp == '0' || k.key == '0')) { sendZoom(YW_ZOOM_RESET); return true; }
            bool shift = k.mods & M_SHIFT;
            if (ctrl && (k.key == 't' || k.cp == 't')) { sendTab(YW_TAB_NEW); return true; }
            if (ctrl && (k.key == 'w' || k.cp == 'w')) { sendTab(YW_TAB_CLOSE, tabActive); return true; }
            if (ctrl && (k.key == 'd' || k.cp == 'd')) { toggleMark(); return true; }
            if (ctrl && (k.key == 'h' || k.cp == 'h')) { navigate("yvak://history"); return true; }
            if (alt && k.key == K_HOME) { goHome(); return true; }
            if (ctrl && k.key == K_TAB && tabCount > 1) {
                sendTab(YW_TAB_SELECT, (tabActive + (shift ? tabCount - 1 : 1)) % tabCount);
                return true;
            }
        }
        u32 sym = keysym(k);
        if (!sym) return false;
        yw_event e{};
        e.type = YW_EV_KEY; e.key = sym; e.mods = wpeMods(k.mods);
        e.pressed = k.down ? 1 : 0;
        send(e);
        return true;
    }

    // Над картинкой программы - её указатель (YW_CURSOR), над панелью адреса - свой.
    int cursorAt(int x, int y) override {
        (void)x;
        if (!w || (chrome && y < TB)) return CUR_ARROW;
        u32 k = w->cursor;
        return k < CUR_COUNT ? (int)k : CUR_ARROW;
    }

    bool onCloseRequest() override {
        // Программа сама решает, закрываться ли: окно уйдёт, когда она закроет устройство.
        if (w && (w->openFlags & YW_SELFCLOSE)) { sendSimple(YW_EV_CLOSE); return false; }
        if (wm::touchGrab() == this) wm::setTouchGrab(nullptr);
        if (w) {
            sendSimple(YW_EV_CLOSE);
            w->uiClosed = true;
            w->ui = nullptr;
            w = nullptr;
        }
        return true;
    }
};

// Корень Linux, где есть нужная программа (по умолчанию WebKit): настройка linux.root,
// иначе привычные места. Сжатый корень с раздела EFI несёт только браузер, без X11:
// Resona и Терраграф там ловили "файл не найден" на /usr/bin/yx11, хотя полный корень
// с X11 лежал на разделе данных.
bool findRoot(char* out, int cap, const char* need = "/usr/bin/ywpe") {
    const char* c = cfg("linux.root", "");
    auto ok = [need](const char* r) {
        char p[300];
        scopy(p, r, sizeof(p));
        int l = (int)strlen(p);
        scopy(p + l, need, (int)sizeof(p) - l);
        fs::Node* n = fs::resolve(p, nullptr);
        return n && !n->isDir;
    };
    if (*c && ok(c)) { scopy(out, c, cap); return true; }
    // Сначала свой сжатый корень с раздела EFI (идёт с системой), потом папка на
    // разделе данных: так браузер работает и на флешке без раздела данных.
    linuxpack::mountAll();
    static const char* FIXED[] = { "/linux/debian", "/home/linux/debian" };
    for (const char* f : FIXED) if (ok(f)) { scopy(out, f, cap); return true; }
    // Флешки и разделы: /media/<имя>/linux/debian или /media/<имя>/deb.
    fs::Node* media = fs::resolve("/media", nullptr);
    if (media) {
        fs::list(media);
        for (fs::Node* m = media->firstChild; m; m = m->nextSibling) {
            if (!m->isDir) continue;
            static const char* SUBS[] = { "/linux/debian", "/deb" };
            for (const char* sub : SUBS) {
                char p[300] = "/media/";
                int l = (int)strlen(p);
                scopy(p + l, m->name, (int)sizeof(p) - l);
                l = (int)strlen(p);
                scopy(p + l, sub, (int)sizeof(p) - l);
                if (ok(p)) { scopy(out, p, cap); return true; }
            }
        }
    }
    return false;
}
}  // namespace

bool webkitAvailable() { char r[256]; return findRoot(r, sizeof(r)); }

bool webkitInstalledQuick() {
    if (!cfgInt("browser.webkit", 1)) return false;
    auto has = [](const char* root) {
        if (!root || !*root) return false;
        char p[300];
        scopy(p, root, sizeof(p));
        int l = (int)strlen(p);
        scopy(p + l, "/usr/bin/ywpe", (int)sizeof(p) - l);
        fs::Node* n = fs::resolve(p, nullptr);
        return n && !n->isDir;
    };
    return has(cfg("linux.root", "")) || has("/linux/debian") || has("/home/linux/debian");
}
bool linuxRootPath(char* out, int cap) { return findRoot(out, cap); }

void ensureMediaDir(const char* root);

bool launchWebKit(const char* url) {
    char root[256];
    if (!findRoot(root, sizeof(root))) return false;
    // Без адреса - домашняя страница из настроек Ындекса, по умолчанию его главная.
    char home[URL_CAP];
    if (!url || !*url) { browserHomeUrl(home, sizeof(home)); url = home; }
    // Файлы ЫвакОС видны WebKit по тем же путям: /home и /media подставлены в корень.
    // Так у страницы с диска работают относительные ссылки на скрипты, стили, картинки
    // и видео в соседних папках. Файл из другого места - через папку /media/file.
    char local[URL_CAP];
    if (!strncmp(url, "file://", 7)) url += 7;
    lx::Mount mounts[3] = { { "/home", "/home" }, { "/media", "/media" }, {} };
    int nm = 2;
    char dir[URL_CAP];
    if (url[0] == '/' && strncmp(url, "/home/", 6) && strncmp(url, "/media/", 7)) {
        scopy(dir, url, sizeof(dir));
        char* slash = nullptr;
        for (char* c = dir; *c; ++c) if (*c == '/') slash = c;
        scopy(local, "/media/file/", sizeof(local));
        scopy(local + 12, slash + 1, (int)sizeof(local) - 12);
        if (slash == dir) slash[1] = 0; else *slash = 0;
        mounts[nm++] = { "/media/file", dir };
        url = local;
    }
    ensureMediaDir(root);
    const char* argv[3] = { "ywpe", "-c", url };
    char err[160] = {};
    // Кэш страниц WebKit - в памяти (/tmp программы Linux). На флешке он давал поток мелких
    // записей под замком ФС, и на тяжёлых сайтах вставал весь стол. Куки и вход на сайты
    // остаются в /root на разделе данных.
    // Реестр модулей GStreamer пишется редко и долго строится заново: он остаётся на диске.
    // Видео - мимо GL: OpenGL у нас программный (llvmpipe), а GL-приёмник GStreamer
    // ронял процесс страницы на eglDestroySync (журнал 0020), и вместо видео было белое поле.
    static const char* const ENV[] = { "XDG_CACHE_HOME=/tmp/cache",
                                       "GST_REGISTRY=/root/.cache/gstreamer-1.0/registry.x86_64.bin",
                                       "WEBKIT_GST_DISABLE_GL_SINK=1", "WEBKIT_GST_DMABUF_SINK_DISABLED=1", nullptr };
    int pid = lx::spawnMounted(root, "/usr/bin/ywpe", "/root", 3, argv, mounts, nm, err, sizeof(err), ENV);
    if (pid < 0) return false;
    const AppInfo* bi = findApp("browser");
    beginLaunch(pid, bi ? (int)(bi - appAt(0)) : -1, "app-browser");
    lx::reap(pid);        // окно своё, терминала нет: процесс приберёт себя сам
    return true;
}

// Подключённые папки висят в /media корня, а слой Linux ищет их по готовому пути: без самой
// /media (в свежем корне Debian её нет) /media/file не находилась вовсе.
void ensureMediaDir(const char* root) {
    char p[300];
    scopy(p, root, sizeof(p));
    int l = (int)strlen(p);
    scopy(p + l, "/media", (int)sizeof(p) - l);
    if (!fs::resolve(p, nullptr)) fs::mkdirs(p);
}

// Папка файла видна программе как /media/file: путь ЫвакОС внутри корня не существует.
bool launchLinuxPlayer(const char* path) {
    char root[256];
    if (!findRoot(root, sizeof(root)) || !path || !*path) return false;
    char dir[256], file[300] = "/media/file/";
    scopy(dir, path, sizeof(dir));
    char* slash = nullptr;
    for (char* c = dir; *c; ++c) if (*c == '/') slash = c;
    if (!slash) return false;
    scopy(file + 12, slash + 1, (int)sizeof(file) - 12);
    if (slash == dir) slash[1] = 0; else *slash = 0;
    ensureMediaDir(root);
    const lx::Mount mounts[] = { { "/media/file", dir } };
    const char* argv[2] = { "yplay", file };
    char err[160] = {};
    int pid = lx::spawnMounted(root, "/usr/bin/yplay", "/root", 2, argv, mounts, 1, err, sizeof(err));
    if (pid < 0) return false;
    // Окно проигрывателя появляется через секунду: без отклика файл открывают ещё раз.
    beginLaunch(pid, -1, "app-audias");
    lx::reap(pid);
    return true;
}

// Дом программы с окном - папка пользователя: туда смотрят окна "Открыть" и "Сохранить".
// Свои настройки и кеши она при этом держит в /root, чтобы не сорить в домашней папке.
constexpr const char* APP_HOME[] = {
    "HOME=/media/home", "XDG_CONFIG_HOME=/root/.config", "XDG_CACHE_HOME=/root/.cache",
    "XDG_DATA_HOME=/root/.local/share",
};
constexpr int APP_HOME_N = sizeof(APP_HOME) / sizeof(APP_HOME[0]);

// Папки пользователя для боковой панели этих окон. Своих правок не затираем.
void writeUserDirs() {
    char dir[256], file[288];
    lx::userRootDir(dir, sizeof(dir) - 16);
    scopy(dir + strlen(dir), "/.config", 16);
    scopy(file, dir, sizeof(file));
    scopy(file + strlen(file), "/user-dirs.dirs", 20);
    if (fs::resolve(file, nullptr)) return;
    static constexpr char TEXT[] =
        "XDG_DESKTOP_DIR=\"$HOME/Desktop\"\n"
        "XDG_DOCUMENTS_DIR=\"$HOME/Документы\"\n"
        "XDG_DOWNLOAD_DIR=\"$HOME/Загрузки\"\n"
        "XDG_PICTURES_DIR=\"$HOME/Картинки\"\n"
        "XDG_MUSIC_DIR=\"$HOME/Музыка\"\n";
    if (!fs::mkdirs(dir) || !fs::writeLater(file, TEXT, sizeof(TEXT) - 1)) klog::f("lx: не записал %s\n", file);
}

bool launchLinuxApp(const char* appDir, const char* run, bool x11, const char* name, const char* icon) {
    char root[256];
    if (!findRoot(root, sizeof(root), x11 ? "/usr/bin/yx11" : "/usr/bin/ywpe")) {
        notify(name, x11 ? "Нужен слой Linux: поставьте его в окне \"Программы Linux\"" : "Нужен слой Linux: поставьте его в окне \"Программы Linux\"",
               "shield-alert", N_WARN);
        return false;
    }
    char home[256];
    fs::pathOf(homeDir(), home, sizeof(home));
    // /tmp в памяти: Xvfb держит там буфер кадра и сокет, флешку этим не мучаем.
    fs::mkdirs("/tmp/linux");
    ensureMediaDir(root);
    const lx::Mount mounts[] = { { "/app", appDir }, { "/media/home", home }, { "/tmp", "/tmp/linux" } };
    const char* argv[5] = { "yx11", "-t", name, run, nullptr };
    char err[160] = {};
    const char* env[APP_HOME_N + 1] = {};
    for (int i = 0; i < APP_HOME_N; ++i) env[i] = APP_HOME[i];
    writeUserDirs();
    int pid = x11 ? lx::spawnMounted(root, "/usr/bin/yx11", "/root", 4, argv, mounts, 3, err, sizeof(err), env)
                  : lx::spawnMounted(root, run, "/root", 1, argv + 3, mounts, 3, err, sizeof(err), env);
    if (pid < 0) {
        char msg[220] = "Не запустилась: ";
        int l = (int)strlen(msg);
        scopy(msg + l, err, (int)sizeof(msg) - l);
        notify(name, msg, "shield-alert", N_WARN);
        return false;
    }
    beginLaunch(pid, -1, icon && *icon ? icon : "app-program");
    lx::reap(pid);
    return true;
}

bool launchLayerApp(const char* id) {
    lxstore::LaunchInfo info;
    if (!lxstore::launchInfo(id, info)) { notify("Программы Linux", "Программа не открылась: её слой повреждён, поставьте заново", "shield-alert", N_WARN); return false; }
    if (info.terminal) {
        const char* argv[] = { info.run, nullptr };
        return launchLinuxTerminal(info.run, 1, argv, info.name) != nullptr;
    }
    char root[256], home[256], layer[64] = "/linux/apps/";
    if (!findRoot(root, sizeof(root), "/usr/bin/yx11")) { notify(info.name, "Слой Linux не подключён: откройте \"Программы Linux\"", "shield-alert", N_WARN); return false; }
    scopy(layer + strlen(layer), id, (int)(sizeof(layer) - strlen(layer)));
    fs::pathOf(homeDir(), home, sizeof(home));
    fs::mkdirs("/tmp/linux");
    ensureMediaDir(root);
    const lx::Mount mounts[] = { { "/", layer }, { "/media/home", home }, { "/tmp", "/tmp/linux" } };
    const char* argv[] = { "yx11", "-t", info.name, info.run, nullptr };
    // Переменные программы через пробел, язык - как у системы.
    constexpr int ENV_MAX = 14;
    const char* env[ENV_MAX + 1] = {};
    int n = 0;
    for (const char* e : APP_HOME) env[n++] = e;
    writeUserDirs();
    if (!ui::locale::english) env[n++] = "LANG=ru_RU.UTF-8";
    for (char* s = info.env; *s && n < ENV_MAX;) {
        env[n++] = s;
        while (*s && *s != ' ') ++s;
        if (*s) *s++ = 0;
    }
    char err[160] = {};
    int pid = lx::spawnMounted(root, "/usr/bin/yx11", "/media/home", 4, argv, mounts, 3, err, sizeof(err), env);
    if (pid < 0) {
        char msg[220] = "Не запустилась: ";
        int l = (int)strlen(msg);
        scopy(msg + l, err, (int)sizeof(msg) - l);
        notify(info.name, msg, "shield-alert", N_WARN);
        return false;
    }
    beginLaunch(pid, -1, info.icon);
    lx::reap(pid);
    return true;
}

void lxWindowsTick() {
    if (g_launches.n) pruneLaunches();
    // Корень Linux подключается фоновым потоком секунды после входа: как только в нём
    // нашёлся WebKit, классический Ындекс уходит из Пуска.
    static u32 wkCheckedAt = 0;
    static bool wkFound = false;
    if (!wkFound && nowMs() - wkCheckedAt > 3000) {
        wkCheckedAt = nowMs();
        wkFound = webkitInstalledQuick();
        if (wkFound) setClassicBrowserHidden(true);
    }
    // WebKit открывает окно сразу, а первый кадр рисует секунды через три: иконка прыгает,
    // пока в окне запущенной программы не появится картинка.
    const char* waitIcon = g_launches.n ? g_launches.p[g_launches.n - 1].icon : nullptr;
    for (int i = 0; i < lx::MAX_LXWIN; ++i) {
        LxWin* w = lx::lxWindow(i);
        if (!w) continue;
        auto* ui = static_cast<LxWindow*>(w->ui);
        if (w->fdClosed) {
            if (ui) { ui->w = nullptr; ui->close(); }
            w->ui = nullptr;
            lx::lxWindowFree(i);
            continue;
        }
        if (w->wantOpen && !ui && !w->uiClosed) {
            int s = fb::uiScale() > 0 ? fb::uiScale() : 1;   // программа меряет в пикселях
            auto* nw = new LxWindow(w, (int)w->reqW / s, (int)w->reqH / s, (w->openFlags & YW_CHROME) != 0);
            nw->shownReq = w->reqSeq;
            lfx::Pending pl;
            if (g_launches.take(w->launchTag, pl)) { g_known[g_knownNext] = pl; g_knownNext = (g_knownNext + 1) % KNOWN; }
            if (const auto* k = knownLaunch(w->launchTag)) {
                nw->appId = k->app;
                if (k->icon[0]) nw->setIcon(k->icon);
            }
            w->ui = nw;
            // LibreOffice берёт размер по экрану Xvfb, а тот бывает больше настоящего.
            if ((int)w->reqW / s > wm::screenW() - 16 || (int)w->reqH / s > wm::screenH() - 64) nw->fitRequest();
            nw->centerOn(nullptr);
            wm::add(nw, true);
            nw->sendSize();
            ui = nw;
        }
        if (ui && !w->frameSeq && !waitIcon) {
            const auto* k = knownLaunch(w->launchTag);
            if (k && wm::nowMs() - k->start < lfx::TIMEOUT_MS) waitIcon = k->icon;
        }
    }
    if (waitIcon) wm::startLaunchFeedback(waitIcon);
    else wm::stopLaunchFeedback();
}
}
