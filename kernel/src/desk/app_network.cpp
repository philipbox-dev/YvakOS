// ЫвакОС - окно "Сетевые папки" (см. network.hpp). Сам том в fs/smbvol.cpp.
//
// Запомненные папки лежат в ~/.ывак/сеть/папки, строка на папку, поля через табуляцию:
// компьютер, порт, папка, домен, имя, пароль. Файл открыт только хозяину.
#include "network.hpp"
#include "applist.hpp"
#include "bgjob.hpp"
#include "fileutil.hpp"
#include "../apps/shell.hpp"
#include "../cpu/pit.hpp"
#include "../fs/mount.hpp"
#include "../fs/smbvol.hpp"
#include "../lib/klog.hpp"
#include "../lib/sealed.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include "../net/net.hpp"
#include "../net/smb_find.hpp"
#include "../ui/dialogs.hpp"
#include "../ui/locale.hpp"

namespace yvak::desk {
namespace {
using smbvol::Place;
constexpr int MAX_SAVED = 8, MAX_FOUND = 24, MAX_SHARES = 64, FIND_MS = 1500, POLL_MS = 150;
constexpr int LIST_W = 320, PAD = 20, ROW_H = 50, FIELD_H = 40, BTN_H = 38;
constexpr u64 RETRY_MS = 8000;
constexpr int RETRIES = 6;

void scopy(char* d, const char* s, int cap) { int i = 0; for (; s && s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int n = (int)strlen(d); scopy(d + n, s, cap - n); }
void snum(char* d, int v, int cap) { char t[12]; int n = 0; do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v); int k = 0; while (n && k < cap - 1) d[k++] = t[--n]; d[k] = 0; }
bool samePlace(const Place& a, const Place& b) { return a.port == b.port && !strcmp(a.host, b.host) && !strcmp(a.share, b.share); }

// ---- запомненные ----
Place g_saved[MAX_SAVED];
int g_nsaved = 0;

void loadSaved() {
    sealed::wipe(g_saved, sizeof(g_saved));
    g_nsaved = 0;
    fs::Node* d = appDataDir("сеть");
    fs::Node* f = d && fs::list(d) ? fs::find(d, "папки") : nullptr;
    u64 n = 0;
    char* t = f ? fs::readTemp(f, n) : nullptr;
    if (!t) return;
    for (u64 i = 0; i < n && g_nsaved < MAX_SAVED;) {
        char port[8] = "";
        Place p; memset(&p, 0, sizeof(p));
        struct { char* to; int cap; } F[] = { { p.host, sizeof(p.host) }, { port, sizeof(port) }, { p.share, sizeof(p.share) },
                                              { p.domain, sizeof(p.domain) }, { p.user, sizeof(p.user) }, { p.pass, sizeof(p.pass) } };
        int k = 0, at = 0;
        for (; i < n && t[i] != '\n'; ++i) {
            if (t[i] == '\t') { ++k; at = 0; continue; }
            if (k < 6 && at < F[k].cap - 1) F[k].to[at++] = t[i];
        }
        ++i;
        int v = 0; for (const char* q = port; *q >= '0' && *q <= '9'; ++q) v = v * 10 + (*q - '0');
        p.port = (u16)v;
        if (p.host[0] && p.share[0] && p.port) g_saved[g_nsaved++] = p;
        sealed::wipe(&p, sizeof(p));
    }
    sealed::wipe(t, n);
    heap::kfree(t);
}
bool storeSaved() {
    fs::Node* d = appDataDir("сеть");
    if (!d) return false;
    const int cap = MAX_SAVED * (int)(sizeof(Place) + 16);
    char* t = static_cast<char*>(heap::kmalloc((u64)cap));
    if (!t) return false;
    t[0] = 0;
    for (int i = 0; i < g_nsaved; ++i) {
        const Place& p = g_saved[i];
        char port[8] = ""; snum(port, p.port, sizeof(port));
        const char* F[] = { p.host, port, p.share, p.domain, p.user, p.pass };
        for (int k = 0; k < 6; ++k) { scat(t, F[k], cap); scat(t, k < 5 ? "\t" : "\n", cap); }
    }
    char path[300]; fs::pathOf(d, path, sizeof(path)); scat(path, "/папки", sizeof(path));
    const u64 n = strlen(t);
    fs::Node* f = fs::writePath(path, t, n);
    if (f) f->mode = 0600;
    sealed::wipe(t, n);
    heap::kfree(t);
    return f != nullptr;
}
bool forget(const Place& p) {
    for (int i = 0; i < g_nsaved; ++i) {
        if (!samePlace(g_saved[i], p)) continue;
        for (int k = i; k + 1 < g_nsaved; ++k) g_saved[k] = g_saved[k + 1];
        sealed::wipe(&g_saved[--g_nsaved], sizeof(Place));
        return true;
    }
    return false;
}
bool keep(const Place& p) {
    forget(p);
    if (g_nsaved == MAX_SAVED) return false;
    g_saved[g_nsaved++] = p;
    return storeSaved();
}

// ---- работы с сетью ----
struct FindJob : BgJob { smbvol::Computer c[MAX_FOUND]; int n = 0; void run() override { n = smbvol::discover(c, MAX_FOUND, FIND_MS); } };
struct ShareJob : BgJob {
    Place p; smbvol::Share s[MAX_SHARES]; int n = 0; const char* why = "";
    ~ShareJob() override { sealed::wipe(&p, sizeof(p)); }
    void run() override { n = smbvol::shares(p, s, MAX_SHARES, why); }
};
struct MountJob : BgJob {
    Place p; bool ok = false; const char* why = ""; char name[64] = "";
    ~MountJob() override { sealed::wipe(&p, sizeof(p)); }
    void run() override { ok = smbvol::attach(p, name, sizeof(name), why); }
};
struct AutoJob : BgJob {
    Place p[MAX_SAVED]; bool ok[MAX_SAVED] = {}; int n = 0;
    ~AutoJob() override { sealed::wipe(p, sizeof(p)); }
    void run() override {
        for (int i = 0; i < n && !stop; ++i) {
            char nm[64]; const char* why = "";
            ok[i] = smbvol::attached(p[i]) || smbvol::attach(p[i], nm, sizeof(nm), why);
            if (stop) smbvol::detachAll();                               // пользователь вышел, пока подключались
        }
    }
};

class NetworkWin : public Form {
public:
    enum Kind { SAVED, COMPUTER, SHARE, BACK };
    struct Item { Kind kind; char title[96], sub[128]; int at; };
    Item rows[MAX_SAVED + MAX_FOUND + MAX_SHARES + 1];
    int n = 0;
    ListView* list;
    TextField *addr, *user, *pass;
    Label *lAddr, *lUser, *lPass, *lState;
    CheckBox *cShow, *cKeep;
    Button *bGo, *bFind, *bForget;
    FindJob* finding = nullptr;
    ShareJob* asking = nullptr;
    MountJob* joining = nullptr;
    smbvol::Computer found[MAX_FOUND];
    int nfound = 0;
    bool inside = false;                       // в списке папки одного компьютера

    explicit NetworkWin(const char* where) : Form("Сетевые папки", 860, 500) {
        minW = 760; minH = 460;
        NetworkWin* self = this;
        list = add(new ListView());
        list->rowH = ROW_H;
        scopy(list->emptyIcon, "network", sizeof(list->emptyIcon));
        list->count = [self]() { return self->n; };
        list->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool) { self->paintOne(p, i, r, sel); };
        list->onSelect = [self](int i) { self->pick(i); };
        list->onActivate = [self](int i) { self->pick(i); if (i >= 0 && i < self->n) self->go(); };
        lAddr = add(new Label("Адрес", fonts().bodySemi));
        addr = add(new TextField("\\\\компьютер\\папка"));
        lUser = add(new Label("Имя на том компьютере", fonts().bodySemi));
        user = add(new TextField("Пусто: без имени"));
        lPass = add(new Label("Пароль", fonts().bodySemi));
        pass = add(new TextField(""));
        pass->password = true;
        cShow = add(new CheckBox("Показать пароль"));
        cShow->onChange = [self]() { self->pass->password = !self->cShow->on; self->pass->invalidate(); };
        cKeep = add(new CheckBox("Подключать при входе (пароль сохранится)"));
        lState = add(new Label("", fonts().small)); lState->wrap = true; lState->role = 1;
        bGo = add(new Button("Показать папки", BTN_PRIMARY));
        bGo->onClick = [self]() { self->go(); };
        bFind = add(new Button("Искать снова", BTN_SECONDARY, "refresh-cw"));
        bFind->onClick = [self]() { self->find(); };
        bForget = add(new Button("Забыть", BTN_GHOST, "trash-2"));
        bForget->onClick = [self]() { self->drop(); };
        addr->onChange = [self]() { self->buttons(); };
        addr->onEnter = user->onEnter = pass->onEnter = [self]() { self->go(); };
        layout();
        if (where && where[0]) addr->setText(where);
        find();
        setTimer(POLL_MS);
        setFocus(addr);
    }
    ~NetworkWin() override { bgRelease(finding); bgRelease(asking); bgRelease(joining); sealed::wipe(pass->buf, sizeof(pass->buf)); }

    bool busy() const { return asking || joining; }
    void say(const char* s, bool error = false) { lState->role = error ? 4 : 1; lState->setText(locale::tr(s)); invalidate(); }

    bool place(Place& p, net::smb::Address& a) {
        memset(&p, 0, sizeof(p));
        if (!net::smb::parseAddress(addr->value(), a)) return false;
        scopy(p.host, a.host, sizeof(p.host)); scopy(p.share, a.share, sizeof(p.share)); p.port = a.port;
        // Имя бывает с доменом: ДОМЕН\имя.
        const char* u = user->value(); const char* cut = nullptr;
        for (const char* q = u; *q; ++q) if (*q == '\\') cut = q;
        if (cut) { int k = (int)(cut - u) + 1; scopy(p.domain, u, k < (int)sizeof(p.domain) ? k : (int)sizeof(p.domain)); u = cut + 1; }
        scopy(p.user, u, sizeof(p.user)); scopy(p.pass, pass->value(), sizeof(p.pass));
        return true;
    }

    void fill() {
        n = 0;
        if (!inside) {
            for (int i = 0; i < g_nsaved; ++i) {
                Item& r = rows[n++]; r.kind = SAVED; r.at = i;
                scopy(r.title, g_saved[i].share, sizeof(r.title)); scopy(r.sub, g_saved[i].host, sizeof(r.sub));
                scat(r.sub, locale::tr(smbvol::attached(g_saved[i]) ? ", подключена" : ", запомнена"), sizeof(r.sub));
            }
            for (int i = 0; i < nfound; ++i) { Item& r = rows[n++]; r.kind = COMPUTER; r.at = i; scopy(r.title, found[i].name, sizeof(r.title)); scopy(r.sub, found[i].host, sizeof(r.sub)); }
        }
        scopy(list->emptyText, locale::tr(finding ? "Ищу компьютеры" : "Компьютеров не видно"), sizeof(list->emptyText));
        scopy(list->emptySub, finding ? "" : locale::tr("Впишите адрес справа: многие компьютеры на поиск не отвечают"), sizeof(list->emptySub));
        list->reset();
        buttons();
    }
    void find() {
        inside = false;
        bgRelease(finding);
        finding = new FindJob();
        if (!bgStart(finding)) { delete finding; finding = nullptr; }
        fill();
    }
    void pick(int i) {
        if (i < 0 || i >= n || busy()) return;
        const Item& r = rows[i];
        char t[256] = "\\\\";
        auto port = [&](int v) { if (v == net::smb::PORT) return; char d[8] = ""; snum(d, v, sizeof(d)); scat(t, ":", sizeof(t)); scat(t, d, sizeof(t)); };
        if (r.kind == SAVED) {
            const Place& p = g_saved[r.at];
            scat(t, p.host, sizeof(t)); port(p.port); scat(t, "\\", sizeof(t)); scat(t, p.share, sizeof(t));
            char u[170] = "";
            if (p.domain[0]) { scat(u, p.domain, sizeof(u)); scat(u, "\\", sizeof(u)); }
            scat(u, p.user, sizeof(u));
            user->setText(u); pass->setText(p.pass);
            cKeep->on = true;
        } else if (r.kind == COMPUTER) scat(t, found[r.at].host, sizeof(t));
        else if (r.kind == SHARE) {
            net::smb::Address a;
            if (!net::smb::parseAddress(addr->value(), a)) return;
            scat(t, a.host, sizeof(t)); port(a.port); scat(t, "\\", sizeof(t)); scat(t, r.title, sizeof(t));
        }
        if (r.kind != BACK) addr->setText(t);
        buttons();
    }
    void buttons() {
        net::smb::Address a;
        const bool good = net::smb::parseAddress(addr->value(), a);
        bGo->setText(good && a.share[0] ? "Подключить" : "Показать папки");
        bGo->enabled = good && !busy();
        bFind->enabled = !finding && !busy();
        const int s = list->selected;
        bForget->visible = s >= 0 && s < n && rows[s].kind == SAVED;
        invalidate();
    }
    void go() {
        if (busy()) return;
        const int s = list->selected;
        if (s >= 0 && s < n && rows[s].kind == BACK) { inside = false; fill(); return; }
        Place p; net::smb::Address a;
        if (!place(p, a)) { say("Такой адрес не подходит. Нужен вид \\\\компьютер\\папка.", true); return; }
        BgJob* j;
        if (a.share[0]) { joining = new MountJob(); joining->p = p; j = joining; }
        else { asking = new ShareJob(); asking->p = p; j = asking; }
        sealed::wipe(&p, sizeof(p));
        if (!bgStart(j)) { delete j; joining = nullptr; asking = nullptr; say("Не хватило памяти", true); return; }
        say("Подключаюсь…");
        buttons();
    }
    void drop() {
        const int s = list->selected;
        if (s < 0 || s >= n || rows[s].kind != SAVED) return;
        const Place p = g_saved[rows[s].at];
        if (forget(p)) storeSaved();
        fill();
    }

    void onTimer() override {
        Form::onTimer();
        if (finding && finding->finished()) {
            nfound = finding->n;
            for (int i = 0; i < nfound; ++i) found[i] = finding->c[i];
            bgRelease(finding); finding = nullptr;
            if (!inside) fill(); else buttons();
        }
        if (asking && asking->finished()) {
            if (asking->n < 0) say(asking->why, true);
            else {
                inside = true; n = 0;
                Item& b = rows[n++]; b.kind = BACK; b.at = 0; scopy(b.title, locale::tr("Все компьютеры"), sizeof(b.title)); b.sub[0] = 0;
                for (int i = 0; i < asking->n; ++i) { Item& r = rows[n++]; r.kind = SHARE; r.at = i; scopy(r.title, asking->s[i].name, sizeof(r.title)); scopy(r.sub, asking->s[i].note, sizeof(r.sub)); }
                list->reset();
                say(asking->n ? "Выберите папку в списке" : "Открытых папок на этом компьютере нет");
            }
            bgRelease(asking); asking = nullptr;
            buttons();
        }
        if (joining && joining->finished()) {
            MountJob* j = joining; joining = nullptr;
            if (!j->ok) { say(j->why, true); bgRelease(j); buttons(); return; }
            if (cKeep->on && !keep(j->p)) notify("Сетевые папки", "Папка подключена, но запомнить её не вышло.", "app-files", N_WARN);
            char path[400] = "/media/"; scat(path, j->name, sizeof(path));
            net::smb::Address a;
            if (net::smb::parseAddress(addr->value(), a) && a.dir[0]) { scat(path, "/", sizeof(path)); scat(path, a.dir, sizeof(path)); }
            bgRelease(j);
            launchFiles(path);
            close();
        }
    }

    void layout() override {
        const int h = clientH(), x = LIST_W + PAD, w = clientW() - x - PAD;
        list->setRect(Rect(0, 0, LIST_W, h - BTN_H - 24));
        bFind->r = Rect(12, h - BTN_H - 12, 150, BTN_H);
        bForget->r = Rect(168, h - BTN_H - 12, 120, BTN_H);
        int y = 16;
        auto pair = [&](Label* l, TextField* f) { l->r = Rect(x, y, w, 24); f->r = Rect(x, y + 26, w, FIELD_H); y += 26 + FIELD_H + 12; };
        pair(lAddr, addr); pair(lUser, user); pair(lPass, pass);
        cShow->r = Rect(x, y, w, 28); y += 32;
        cKeep->r = Rect(x, y, w, 28); y += 38;
        lState->r = Rect(x, y, w, 60);
        bGo->r = Rect(x + w - 190, h - BTN_H - 12, 190, BTN_H);
        invalidate();
    }
    void paintOne(Painter& p, int i, Rect r, bool sel) {
        const Theme& t = theme();
        static const char* const ICON[] = { "network", "monitor", "folder", "arrow-left" };
        const Item& it = rows[i];
        p.icon(ICON[it.kind], 20, r.x + 14, r.y + (r.h - 20) / 2, sel ? t.accent : t.textDim);
        const bool two = it.sub[0];
        p.textIn(Rect(r.x + 46, r.y + (two ? 5 : 0), r.w - 58, two ? 22 : r.h), it.title, fonts().body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (two) p.textIn(Rect(r.x + 46, r.y + 26, r.w - 58, 18), it.sub, fonts().caption, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    void paintContent(Painter& p) override { Form::paintContent(p); p.vline(LIST_W, 0, clientH(), theme().border); }
};

u64 nowMs() { u64 hz = pit::hz() ? pit::hz() : 1000; return pit::ticks() * 1000 / hz; }
AutoJob* g_auto = nullptr;
char g_home[128] = "";
int g_tries = 0;
u64 g_next = 0;
}

void networkTick() {
    const char* home = shell::userHome();
    if (strncmp(home, "/home/", 6) || sessionActive()) return;           // ждём, пока введут пароль
    if (strncmp(home, g_home, sizeof(g_home) - 1)) {
        scopy(g_home, home, sizeof(g_home));
        loadSaved();
        g_tries = g_nsaved ? RETRIES : 0;
        g_next = 0;
    }
    if (g_auto && g_auto->finished()) {
        bool all = true;
        for (int i = 0; i < g_auto->n; ++i) all &= g_auto->ok[i];
        if (all) g_tries = 0;
        else if (!g_tries) notify("Сетевые папки", "Не все запомненные папки подключились. Их компьютер выключен?", "app-files", N_WARN);
        bgRelease(g_auto); g_auto = nullptr;
        g_next = nowMs() + RETRY_MS;
    }
    if (g_auto || !g_tries || nowMs() < g_next) return;
    const net::Netif* nif = net::primary();
    if (!nif || !nif->ip) { g_next = nowMs() + 1000; return; }
    --g_tries;
    g_auto = new AutoJob();
    for (int i = 0; i < g_nsaved; ++i) g_auto->p[g_auto->n++] = g_saved[i];
    if (!bgStart(g_auto)) { delete g_auto; g_auto = nullptr; }
}

void networkLogout() {
    if (g_auto) { g_auto->stop = true; bgRelease(g_auto); g_auto = nullptr; }
    smbvol::detachAll();
    sealed::wipe(g_saved, sizeof(g_saved));
    g_nsaved = 0; g_tries = 0; g_home[0] = 0;
}

Window* launchNetwork(const char* arg) {
    NetworkWin* w = new NetworkWin(arg);
    w->setIcon("app-files");
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}
}
