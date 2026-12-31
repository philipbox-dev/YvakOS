// ЫвакОС - окно "Резервные копии": выбор диска, список копий, возврат файлов. Сама работа
// идёт в backups.cpp своим потоком, окно раз в четверть секунды спрашивает состояние.
#include "applist.hpp"
#include "backups.hpp"
#include "fileutil.hpp"
#include "sealed_file.hpp"
#include "versions.hpp"
#include "../fs/mount.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"
#include "../ui/locale.hpp"
#include "../ui/dialogs.hpp"

namespace yvak::desk {
namespace {
using namespace backups;
constexpr int MIN_PASS = 8, MAX_DISKS = 12, MAX_SKIP_ROWS = 24, POLL_MS = 250;
constexpr int PERIODS[] = { 0, 1, 24, 168 };               // часов между копиями

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int l = (int)strlen(d); if (l < cap) scopy(d + l, s, cap - l); }
void sput(char* d, u64 v, int cap) { char t[24]; int k = 24; t[--k] = 0; do { t[--k] = (char)('0' + v % 10); v /= 10; } while (v); scat(d, t + k, cap); }
int letters(const char* s) { int n = 0; for (; *s; ++s) if ((*s & 0xC0) != 0x80) ++n; return n; }

const char* doing(Op op) {
    switch (op) {
        case B_SETUP: return "Готовлю диск";
        case B_ATTACH: return "Открываю копии на диске";
        case B_RUN: return "Делаю копию";
        case B_OPEN: return "Открываю копию";
        case B_RESTORE: return "Возвращаю файлы";
        case B_VERIFY: return "Проверяю копию";
        case B_FORGET: return "Удаляю копию";
        default: return "Ищу в копиях";
    }
}

struct Disk {
    char path[512], name[64], folder[1024];                // folder - копии, которые уже лежат на диске
    u64 freeBytes;
    bool same, sealed;                                     // тот же диск, что и у системы; копии под паролем
};

class BackupWin : public Form {
public:
    Disk disk[MAX_DISKS];
    int ndisk = 0;
    u32 seenDisks = ~0u, seq = 0;
    State st;
    bool on = false;
    // выбор диска
    ListView* disks;
    TextField *pass, *again;
    Button* bStart;
    const char* why = "";
    // копии настроены
    Button *bRun, *bOpen, *bBack, *bMore, *bSkip, *bOff;
    Dropdown* every;
    ListView* copies;
    Switch* swVers;
    Button* bVers;
    char versText[128] = "";
    char skipName[MAX_SKIP_ROWS][128];                     // строки меню живут, пока оно открыто

    BackupWin() : Form("Резервные копии", 780, 620) {
        minW = 680; minH = 540;
        BackupWin* self = this;
        disks = add(new ListView());
        disks->rowH = 56;
        scopy(disks->emptyIcon, "hard-drive", sizeof(disks->emptyIcon));
        scopy(disks->emptyText, "Подключите диск или флешку", sizeof(disks->emptyText));
        scopy(disks->emptySub, "Копии хранятся отдельно от компьютера", sizeof(disks->emptySub));
        disks->count = [self]() { return self->ndisk; };
        disks->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->diskRow(p, i, r, sel, hov); };
        disks->onSelect = [self](int) { self->why = ""; self->layout(); self->invalidate(); };
        pass = add(new TextField("Пароль, можно оставить пустым"));
        again = add(new TextField("Пароль ещё раз"));
        pass->password = again->password = true;
        pass->onChange = [self]() { self->layout(); self->invalidate(); };
        pass->onEnter = [self]() { if (self->again->visible) self->setFocus(self->again); else self->start(); };
        again->onEnter = [self]() { self->start(); };
        bStart = add(new Button("Начать", BTN_PRIMARY, "archive"));
        bStart->onClick = [self]() { self->start(); };

        bRun = add(new Button("Сделать копию", BTN_PRIMARY, "archive"));
        bRun->onClick = [self]() { if (self->st.op != B_NONE) stop(); else backups::run(); self->poll(); };
        every = add(new Dropdown());
        every->add("Только вручную"); every->add("Каждый час"); every->add("Каждый день"); every->add("Каждую неделю");
        every->onChange = [](int i) { setCfgInt("backup.every", PERIODS[i]); };
        int h = cfgInt("backup.every", 24);
        for (int i = 0; i < 4; ++i) if (PERIODS[i] == h) every->selected = i;
        bSkip = add(new Button("Что не копировать", BTN_SECONDARY, "folder"));
        bSkip->onClick = [self]() { self->skipMenu(); };
        copies = add(new ListView());
        copies->rowH = 42;
        scopy(copies->emptyIcon, "archive", sizeof(copies->emptyIcon));
        copies->count = [self]() { return self->st.n; };
        copies->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->copyRow(p, i, r, sel, hov); };
        copies->onSelect = [self](int) { self->sync(); };
        copies->onActivate = [self](int i) { self->act(1, i); };
        copies->onContext = [self](int i, int x, int y) { if (i >= 0) self->copyMenu(i, x, y); };
        bOpen = add(new Button("Открыть", BTN_SECONDARY, "folder-open"));
        bOpen->onClick = [self]() { self->act(1, self->copies->selected); };
        bBack = add(new Button("Вернуть файлы", BTN_SECONDARY, "archive-restore"));
        bBack->onClick = [self]() { self->act(2, self->copies->selected); };
        bMore = add(new Button("", BTN_ICON, "ellipsis"));
        bMore->onClick = [self]() { if (self->copies->selected >= 0) { Point a = self->toScreen(self->bMore->r.x, self->bMore->r.bottom()); self->copyMenu(self->copies->selected, a.x, a.y); } };
        bOff = add(new Button("Отключить копии", BTN_GHOST));
        bOff->onClick = [self]() { self->askOff(); };
        swVers = add(new Switch(cfgInt("versions.on", 1)));
        swVers->onChange = [self]() { setCfgInt("versions.on", self->swVers->on); };
        bVers = add(new Button("Очистить", BTN_GHOST));
        bVers->onClick = [self]() {
            messageBox(self, "Прежние версии", "Все отложенные версии файлов сотрутся. Сами файлы останутся как есть.", "Очистить|Отмена", DLG_QUESTION,
                       [self](int r) { if (r == 0) { versions::clearAll(); self->countVersions(); } });
        };
        st = state();
        on = st.on;
        seq = st.seq;
        poll();
        countVersions();
        layout();
        setTimer(POLL_MS);
    }
    ~BackupWin() override { hide(); }
    static void wipe(TextField* t) { sealed::wipe(t->buf, sizeof(t->buf)); t->setText(""); }
    void hide() { wipe(pass); wipe(again); }

    void countVersions() {
        u64 b; u32 f, n;
        versions::usage(b, f, n);
        char z[32];
        sizeText(b, z);
        scopy(versText, locale::part("Отложено версий: "), sizeof(versText)); sput(versText, n, sizeof(versText)); scat(versText, ", ", sizeof(versText)); scat(versText, z, sizeof(versText));
        bVers->enabled = n > 0;
        invalidate();
    }

    // ---- состояние ----
    void listDisks() {
        seenDisks = mount::changes();
        char was[512] = "";
        if (disks->selected >= 0 && disks->selected < ndisk) scopy(was, disk[disks->selected].path, sizeof(was));
        ndisk = 0;
        {
            MutexGuard g(fs::treeLock());
            for (int i = 0; i < mount::MAX_MOUNTS && ndisk < MAX_DISKS; ++i) {
                const mount::Mounted* m = mount::at(i);
                if (!m || !m->root || !m->v || m->v->readOnlyMount || fs::readOnly(m->root)) continue;
                Disk& d = disk[ndisk++];
                fs::pathOf(m->root, d.path, sizeof(d.path));
                scopy(d.name, m->name, sizeof(d.name));
                d.freeBytes = m->v->freeBytes();
                d.same = m->dev == mount::homeDev();
            }
        }
        disks->selected = -1;
        for (int i = 0; i < ndisk; ++i) {
            disk[i].sealed = false;
            if (!existing(disk[i].path, disk[i].folder, sizeof(disk[i].folder), disk[i].sealed)) disk[i].folder[0] = 0;
            if (!strcmp(disk[i].path, was)) disks->selected = i;
        }
        if (disks->selected < 0) for (int i = ndisk; i-- > 0;) if (!disk[i].same) disks->selected = i;
        layout();
    }
    void poll() {
        st = state();
        if (st.on != on) { on = st.on; hide(); why = ""; if (on) every->focus(); }
        if (!on && seenDisks != mount::changes()) listDisks();
        if (st.seq != seq) { seq = st.seq; if (!on) listDisks(); countVersions(); }
        if (copies->selected >= st.n) copies->selected = st.n - 1;
        if (copies->selected < 0 && st.n) copies->selected = 0;
        sync();
        layout();
        invalidate();
    }
    void sync() {
        bool busy = st.op != B_NONE, pick = copies->selected >= 0 && copies->selected < st.n;
        bRun->setText(busy ? "Остановить" : "Сделать копию");
        scopy(bRun->icon, busy ? "x" : "archive", sizeof(bRun->icon));
        bRun->enabled = busy || st.here;
        bOpen->enabled = bBack->enabled = bMore->enabled = pick && !busy && st.here;
        bStart->enabled = !busy && disks->selected >= 0;
        scopy(copies->emptyText, st.here ? "Копий пока нет" : "Диск с копиями не подключён", sizeof(copies->emptyText));
        scopy(copies->emptySub, st.here ? "" : "Вставьте его, и список появится", sizeof(copies->emptySub));
    }
    void onTimer() override { Form::onTimer(); poll(); }

    // ---- дела ----
    void start() {
        if (disks->selected < 0 || st.op != B_NONE) return;
        const Disk& d = disk[disks->selected];
        why = "";
        if (d.folder[0]) {
            if (d.sealed && !pass->length()) why = "Эти копии под паролем, введите его.";
            else if (!attach(d.folder, d.sealed ? pass->value() : "")) why = "Сейчас занято, попробуйте ещё раз.";
        } else {
            if (pass->length() && letters(pass->value()) < MIN_PASS) why = "В пароле нужно хотя бы 8 знаков.";
            else if (strcmp(pass->value(), again->visible ? again->value() : "")) why = "Пароли не совпали.";
            else if (!setup(d.path, pass->value())) why = "Сейчас занято, попробуйте ещё раз.";
        }
        poll();
    }
    void act(int what, int i) {
        if (i < 0 || i >= st.n || st.op != B_NONE) return;
        u32 c = st.copies[i];
        BackupWin* self = this;
        if (what == 1) open(c);
        else if (what == 2)
            messageBox(this, "Вернуть файлы", "Вернуть только пропавшие файлы или всё, как было в копии? Нынешние файлы, которые придётся заменить, уйдут в Корзину.",
                       "Только пропавшие|Всё как было|Отмена", DLG_QUESTION, [self, c](int r) { if (r == 0 || r == 1) restore(c, r ? M_ALL : M_MISSING); self->poll(); });
        else if (what == 3) verify(c);
        else if (what == 4)
            messageBox(this, "Удалить копию", "Копия сотрётся с диска. Файлы, которые есть в других копиях, там останутся.", "Удалить|Отмена", DLG_WARN,
                       [self, c](int r) { if (r == 0) forget(c); self->poll(); });
        poll();
    }
    void copyMenu(int i, int x, int y) {
        if (!bMore->enabled) return;
        static const MenuItem mi[] = {
            { "Открыть", "folder-open", nullptr, 1, false, false },
            { "Вернуть файлы...", "archive-restore", nullptr, 2, false, false },
            { "Проверить", "shield-check", nullptr, 3, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Удалить копию...", "trash-2", nullptr, 4, false, false },
        };
        BackupWin* self = this;
        showMenu(this, x, y, mi, 5, [self, i](int id) { if (id) self->act(id, i); });
    }
    void askOff() {
        messageBox(this, "Отключить копии", "Новые копии делаться не будут. Готовые останутся на диске, их можно подключить снова.", "Отключить|Отмена", DLG_QUESTION,
                   [](int r) { if (r == 0) turnOff(); });
    }

    // Папки верхнего уровня: отмеченные копируются.
    static bool skipped(const char* name) {
        int n = (int)strlen(name);
        for (const char* s = skipList(); *s;) {
            const char* e = s;
            while (*e && *e != '\n') ++e;
            if (e - s == n && !memcmp(s, name, (u64)n)) return true;
            s = *e ? e + 1 : e;
        }
        return false;
    }
    static void toggleSkip(const char* name) {
        char out[1024] = "";
        bool was = skipped(name);
        int n = (int)strlen(name);
        for (const char* s = skipList(); *s;) {
            const char* e = s;
            while (*e && *e != '\n') ++e;
            char one[256];
            scopy(one, s, imin((int)(e - s) + 1, (int)sizeof(one)));
            if (one[0] && !(e - s == n && !memcmp(s, name, (u64)n))) { if (out[0]) scat(out, "\n", sizeof(out)); scat(out, one, sizeof(out)); }
            s = *e ? e + 1 : e;
        }
        if (!was) { if (out[0]) scat(out, "\n", sizeof(out)); scat(out, name, sizeof(out)); }
        setSkip(out);
    }
    void skipMenu() {
        MenuItem mi[MAX_SKIP_ROWS];
        int n = 0;
        {
            MutexGuard g(fs::treeLock());
            fs::Node* h = homeDir();
            fs::list(h);
            for (fs::Node* c = h->firstChild; c && n < MAX_SKIP_ROWS; c = c->nextSibling) {
                if (!c->isDir || c->name[0] == '.' || strlen(c->name) >= sizeof(skipName[0])) continue;
                scopy(skipName[n], c->name, sizeof(skipName[0]));
                mi[n] = { skipName[n], nullptr, nullptr, n + 1, false, !skipped(c->name) };
                ++n;
            }
        }
        if (!n) return;
        BackupWin* self = this;
        Point a = toScreen(bSkip->r.x, bSkip->r.bottom() + 4);
        showMenu(this, a.x, a.y, mi, n, [self](int id) { if (id > 0) { toggleSkip(self->skipName[id - 1]); self->skipMenu(); } }, 240);
    }

    // ---- вид ----
    void layout() override {
        int w = clientW(), h = clientH();
        disks->visible = bStart->visible = !on;
        bRun->visible = bOpen->visible = bBack->visible = bMore->visible = bSkip->visible = bOff->visible = every->visible = copies->visible = on;
        const Disk* d = !on && disks->selected >= 0 && disks->selected < ndisk ? &disk[disks->selected] : nullptr;
        pass->visible = d && (!d->folder[0] || d->sealed);
        again->visible = d && !d->folder[0] && pass->length() > 0;
        int foot = h - 62;
        swVers->setRect(Rect(w - 24 - 52, foot + 16, 52, 28));
        bVers->setRect(Rect(w - 24 - 52 - 116, foot + 12, 104, 36));
        if (!on) {
            disks->setRect(Rect(24, 84, w - 48, foot - 84 - 156));
            int y = foot - 144;
            pass->setRect(Rect(24, y, (w - 60) / 2, 38));
            again->setRect(Rect(36 + (w - 60) / 2, y, (w - 60) / 2, 38));
            bStart->setText(d && d->folder[0] ? "Подключить копии" : "Начать копировать");
            bStart->setRect(Rect(w - 24 - 220, y + 90, 220, 40));
            return;
        }
        bRun->setRect(Rect(w - 24 - 180, 24, 180, 42));
        int y = 112;
        every->setRect(Rect(24, y, 190, 38));
        bSkip->setRect(Rect(224, y, 210, 38));
        bOff->setRect(Rect(w - 24 - 170, y, 170, 38));
        copies->setRect(Rect(24, 164, w - 48, foot - 164 - 60));
        y = foot - 50;
        bOpen->setRect(Rect(24, y, 130, 38));
        bBack->setRect(Rect(162, y, 180, 38));
        bMore->setRect(Rect(350, y, 38, 38));
    }
    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int w = clientW(), foot = clientH() - 62;
        p.fill(Rect(0, 0, w, clientH()), t.window);
        if (on) paintState(p); else paintChoice(p);
        p.fill(Rect(24, foot, w - 48, 1), withAlpha(t.text, 40));
        p.textIn(Rect(24, foot + 10, w - 260, 20), "Хранить прежние версии файлов", F.bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(24, foot + 32, w - 260, 18), versText, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    void paintChoice(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int w = clientW(), y = clientH() - 62 - 144;
        p.textIn(Rect(24, 18, w - 48, 28), "Куда складывать копии", F.title, t.text, AL_LEFT | AL_VCENTER);
        p.textIn(Rect(24, 48, w - 48, 22), "Копируется ваша папка. Место занимает только то, что поменялось с прошлого раза.", F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (disks->selected < 0) return;
        const Disk& d = disk[disks->selected];
        const char* a = d.folder[0] ? "На этом диске уже есть копии. Их можно подключить и продолжить." : "С паролем копии шифруются. Забытый пароль восстановить нельзя.";
        const char* b = d.same ? "Это диск самой системы: если он сломается, пропадут и копии." : "";
        p.textIn(Rect(24, y + 44, w - 48, 20), a, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(24, y + 64, w - 48, 20), b, F.small, t.warning, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        char s[160] = "";
        if (st.op != B_NONE) { scopy(s, locale::part(doing(st.op)), sizeof(s)); }
        const char* bad = *why ? why : st.trouble;
        p.textIn(Rect(24, y + 96, w - 280, 28), st.op != B_NONE ? s : bad, F.small, st.op != B_NONE ? t.textDim : t.danger, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    void paintState(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int w = clientW() - 48 - 200;
        char s[256], z[32];
        p.textIn(Rect(24, 16, w, 28), st.here ? st.disk : "Диск не подключён", F.title, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (st.here) {
            scopy(s, locale::part("Копии занимают "), sizeof(s)); sizeText(st.usedBytes, z); scat(s, z, sizeof(s));
            scat(s, locale::part(", свободно "), sizeof(s)); sizeText(st.freeBytes, z); scat(s, z, sizeof(s));
            if (st.sealed) scat(s, locale::part(", под паролем"), sizeof(s));
        } else scopy(s, "Копия сделается сама, когда диск появится.", sizeof(s));
        p.textIn(Rect(24, 46, w, 20), s, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (st.op != B_NONE) {
            scopy(s, locale::part(doing(st.op)), sizeof(s));
            if (st.total) {
                scat(s, ": ", sizeof(s)); sizeText(st.done, z); scat(s, z, sizeof(s)); scat(s, locale::part(" из "), sizeof(s)); sizeText(st.total, z); scat(s, z, sizeof(s));
            }
            p.textIn(Rect(24, 68, w, 18), s, F.small, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            Rect bar(24, 92, clientW() - 48, 8);
            p.fillRound(bar, 4, withAlpha(t.text, 30));
            if (st.total) p.fillRound(Rect(bar.x, bar.y, imax(8, (int)((u64)bar.w * (st.done < st.total ? st.done : st.total) / st.total)), 8), 4, t.accent);
        } else if (st.trouble[0]) p.textIn(Rect(24, 72, clientW() - 48, 20), st.trouble, F.small, t.danger, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        else if (st.note[0]) p.textIn(Rect(24, 72, clientW() - 48, 20), st.note, F.small, t.success, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        else if (st.sameDisk) p.textIn(Rect(24, 72, clientW() - 48, 20), "Это диск самой системы: если он сломается, пропадут и копии.", F.small, t.warning, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    static void rowBack(Painter& p, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        if (sel) p.fillRound(r.inset(2), RADIUS_S, withAlpha(t.accent, 46));
        else if (hov) p.fillRound(r.inset(2), RADIUS_S, t.hover);
    }
    void diskRow(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        const Disk& d = disk[i];
        rowBack(p, r, sel, hov);
        p.iconCentered("hard-drive", 24, Rect(r.x + 10, r.y, 36, r.h), t.text);
        p.textIn(Rect(r.x + 58, r.y + 8, r.w - 230, 20), d.name, F.bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(r.x + 58, r.y + 29, r.w - 230, 18), d.folder[0] ? "Здесь уже есть копии" : d.same ? "Диск системы" : "Отдельный диск", F.small, d.folder[0] ? t.success : t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        char s[64], z[32];
        scopy(s, locale::part("Свободно "), sizeof(s));
        sizeText(d.freeBytes, z);
        scat(s, z, sizeof(s));
        p.textIn(Rect(r.right() - 170, r.y, 156, r.h), s, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
    }
    void copyRow(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        rowBack(p, r, sel, hov);
        char d[48];
        dateText(st.copies[i], d);
        p.iconCentered("archive", 18, Rect(r.x + 8, r.y, 30, r.h), t.textDim);
        p.textIn(Rect(r.x + 46, r.y, r.w - 200, r.h), d, F.bodySemi, t.text, AL_LEFT | AL_VCENTER);
        if (!i) p.textIn(Rect(r.right() - 150, r.y, 136, r.h), "Последняя", F.small, t.textDim, AL_RIGHT | AL_VCENTER);
    }
};
}

Window* launchBackup(const char*) {
    BackupWin* w = new BackupWin();
    w->setIcon("app-backup");
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}
}
