// ЫвакОС - окно "Программы Linux": состояние слоя, установка из сети или из архива,
// список программ. Работает служба lx/store.hpp, окно только показывает и просит.
#include "applist.hpp"
#include "fileutil.hpp"
#include "../fs/linuxpack.hpp"
#include "../fs/mount.hpp"
#include "../lib/string.h"
#include "../lx/lx.hpp"
#include "../lx/store.hpp"
#include "../ui/dialogs.hpp"
#include "../ui/icons.hpp"
#include "../ui/widgets.hpp"

namespace yvak::desk {
namespace {
using namespace yvak::ui;
namespace store = yvak::lxstore;

struct Line {
    char b[240] = "";
    int n = 0;
    Line& s(const char* t) { while (t && *t && n < 239) b[n++] = *t++; b[n] = 0; return *this; }
    Line& u(u64 v) {
        char t[24]; int k = 0;
        do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (k && n < 239) b[n++] = t[--k];
        b[n] = 0;
        return *this;
    }
    Line& size(u64 bytes) { char t[48]; sizeText(bytes, t); return s(t); }
};

const char* const KINDS[] = { "Все", "Мои", "Игры", "Творчество", "Работа", "Разработка" };
constexpr Color WHITE = 0xFFFFFFFF;           // цветные значки как есть
constexpr int ROW_H = 68, BTN_W = 132, BTN_H = 38, PAD = 24;

int percent(const store::Progress& p) { return p.total ? (int)(p.done * 100 / p.total) : 0; }

void paintBar(Painter& p, Rect r, int pct) {
    const Theme& t = theme();
    p.fillRound(r, r.h / 2, withAlpha(t.textFaint, 70));
    int w = r.w * pct / 100;
    if (w > r.h) p.fillRound(Rect(r.x, r.y, w, r.h), r.h / 2, t.accent);
}

// Строка списка: значок, имя, описание, справа кнопка. Щелчок по кнопке ловлю сам,
// ListView про место внутри строки не говорит.
class AppRows : public ListView {
public:
    store::App shown[store::MAX_APPS];
    int n = 0, overBtn = -1;
    Fn<void(const store::App&)> onButton;

    AppRows() {
        AppRows* self = this;
        rowH = ROW_H;
        count = [self]() { return self->n; };
        paintRow = [self](Painter& p, int i, Rect r, bool sel, bool) { self->paintApp(p, i, r, sel); };
    }

    void load(int kind) {
        n = 0;
        store::App a;
        for (int i = 0; store::at(i, a); ++i) {
            if (kind == 1 ? !a.have[0] : kind > 1 && strcmp(a.kind, KINDS[kind])) continue;
            shown[n++] = a;
        }
        if (selected >= n) selected = -1;
        invalidate();
    }

    static Rect btnRect(Rect row) { return Rect(row.right() - 16 - BTN_W, row.y + (row.h - BTN_H) / 2, BTN_W, BTN_H); }

    static const char* action(const store::App& a) {
        store::Progress pr = store::progress();
        if (pr.id[0] && !strcmp(pr.id, a.id)) return pr.what == store::W_REMOVE ? "Удаляю" : "Отменить";
        if (store::queued(a.id)) return "В очереди";
        if (!a.have[0]) return "Поставить";
        return updatable(a) ? "Обновить" : "Открыть";
    }
    static bool updatable(const store::App& a) { return a.have[0] && a.version[0] && strcmp(a.have, a.version); }

    void paintApp(Painter& p, int i, Rect r, bool sel) {
        if (i < 0 || i >= n) return;
        const Theme& t = theme();
        const Fonts& F = fonts();
        const store::App& a = shown[i];
        Color main = t.text, dim = t.textDim;
        if (sel) p.fillRound(r.inset(4), RADIUS_S, t.selected);
        char ic[32] = "lx-";
        int k = 3;
        for (const char* c = a.id; *c && k < 31; ++c) ic[k++] = *c;
        ic[k] = 0;
        p.iconCentered(icons::has(ic) ? ic : a.terminal ? "app-terminal" : "app-program", 44, Rect(r.x + 12, r.y, 56, r.h), WHITE);
        Rect b = btnRect(r);
        int x = r.x + 82, w = b.x - x - 16;
        p.textIn(Rect(x, r.y + 11, w, 24), a.name, F.bodySemi, main, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        store::Progress pr = store::progress();
        bool busy = pr.what == store::W_APP && !strcmp(pr.id, a.id);
        if (busy) {
            paintBar(p, Rect(x, r.y + 44, imin(w - 60, 340), 6), percent(pr));
            Line pc; pc.u((u64)percent(pr)).s(" %");
            p.textIn(Rect(x + imin(w - 60, 340) + 10, r.y + 36, 56, 22), pc.b, F.small, dim, AL_LEFT | AL_VCENTER);
        } else {
            Line d; d.s(a.about);
            if (!a.have[0] && a.size) d.s(" · ").size(a.size);
            p.textIn(Rect(x, r.y + 36, w, 20), d.b, F.small, dim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }
        const char* act = action(a);
        bool primary = !strcmp(act, "Поставить") || !strcmp(act, "Обновить");
        bool hot = overBtn == i;
        p.fillRound(b, RADIUS, primary ? (hot ? t.accentHover : t.accent) : withAlpha(t.text, hot ? 40 : 22));
        p.textIn(b, act, F.bodySemi, primary ? t.onAccent : main, AL_CENTER | AL_VCENTER);
    }

    int buttonAt(const MouseEvent& e) {
        int i = rowAt(e.y);
        if (i < 0 || i >= n) return -1;
        return e.x >= r.right() - 32 - BTN_W && e.x < r.right() - 14 ? i : -1;
    }

    void onMouse(const MouseEvent& e) override {
        int b = buttonAt(e);
        if (b != overBtn) { overBtn = b; invalidate(); }
        if (b >= 0 && e.type == MOUSE_DOWN && e.button == 1) { store::App a = shown[b]; if (onButton) onButton(a); return; }
        ListView::onMouse(e);
    }
};

class StoreWindow : public Form {
public:
    static constexpr int HERO_H = 146, NOTE_H = 40, TABS_H = 40, BTN = 40, FOOT_H = 40;
    AppRows* list;
    Segmented* tabs;
    Button *bInstall, *bFile, *bTerm, *bStop, *bDrop, *bRemoveApp;
    u64 seen = 0;
    int programs = -1;
    char fromFile[300] = "";

    StoreWindow() : Form("Программы Linux", 1040, 760) {
        minW = 820; minH = 560;
        setIcon("app-lxstore");
        StoreWindow* self = this;
        bInstall = add(new Button("Скачать и поставить", BTN_PRIMARY, "download"));
        bInstall->onClick = []() {
            if (store::progress().what == store::W_ROOT) store::cancel(); else store::installRoot();
        };
        bFile = add(new Button("Из файла", BTN_SECONDARY, "folder-open"));
        bFile->onClick = [self]() {
            fileDialog(self, FD_OPEN, "Архив yvakos-linux.zip", nullptr, nullptr, [](const char* p) { store::installRootFrom(p); });
        };
        bTerm = add(new Button("Терминал Linux", BTN_SECONDARY, "terminal"));
        bTerm->onClick = []() { launch("lxterm"); };
        bStop = add(new Button("Закрыть все", BTN_SECONDARY, "square"));
        bStop->onClick = [self]() {
            messageBox(self, "Закрыть программы Linux?", "Закроются и браузер с VPN. Несохранённое пропадёт.", "Закрыть все|Отмена", DLG_QUESTION,
                       [](int i) { if (i == 0) lx::killAll(); });
        };
        bDrop = add(new Button("Удалить слой", BTN_GHOST));
        bDrop->onClick = [self]() {
            messageBox(self, "Удалить слой Linux?", "Программы останутся на диске, но без слоя не откроются. Браузер вернётся к старому движку.",
                       "Удалить|Отмена", DLG_WARN, [](int i) { if (i == 0) store::removeRoot(); });
        };
        tabs = add(new Segmented());
        for (const char* k : KINDS) tabs->add(k);
        tabs->onChange = [self](int k) { self->list->reset(); self->list->load(k); self->sync(); };
        list = add(new AppRows());
        copyText(list->emptyText, "Здесь пока пусто", sizeof(list->emptyText));
        copyText(list->emptyIcon, "package", sizeof(list->emptyIcon));
        copyText(list->emptySub, "Список программ приходит с yvak.ru, нужен интернет", sizeof(list->emptySub));
        list->onButton = [self](const store::App& a) { self->press(a); };
        list->onSelect = [self](int) { self->sync(); };
        list->onActivate = [self](int i) { if (i >= 0 && i < self->list->n && self->list->shown[i].have[0]) launchLayerApp(self->list->shown[i].id); };
        bRemoveApp = add(new Button("Удалить", BTN_SECONDARY, "trash-2"));
        bRemoveApp->onClick = [self]() {
            int i = self->list->selected;
            if (i < 0 || i >= self->list->n) return;
            Line q; q.s("Удалить ").s(self->list->shown[i].name).s("?");
            char id[24]; copyText(id, self->list->shown[i].id, sizeof(id));
            struct Id { char v[24]; } keep; copyText(keep.v, id, sizeof(keep.v));
            messageBox(self, q.b, "Ваши файлы и настройки программы останутся.", "Удалить|Отмена", DLG_QUESTION, [keep](int b) { if (b == 0) store::remove(keep.v); });
        };
        setTimer(250);
        store::refresh();
        sync();
    }

    static void copyText(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

    void press(const store::App& a) {
        store::Progress pr = store::progress();
        if (pr.id[0] && !strcmp(pr.id, a.id)) { if (pr.what == store::W_APP) store::cancel(); return; }
        if (store::queued(a.id)) return;
        if (a.have[0] && !AppRows::updatable(a)) { launchLayerApp(a.id); return; }
        if (!linuxpack::rootMounted()) {
            char id[24]; copyText(id, a.id, sizeof(id));
            struct Id { char v[24]; } keep; copyText(keep.v, id, sizeof(keep.v));
            Line q; q.s("Скачаю слой (").size(store::rootDownload()).s("), потом саму программу. Слой ставится один раз.");
            messageBox(this, "Сначала нужен слой Linux", q.b, "Поставить|Отмена", DLG_QUESTION,
                       [keep](int b) { if (b == 0) { store::installRoot(); store::install(keep.v); } });
            return;
        }
        store::install(a.id);
    }

    void offerFile(const char* path) {
        copyText(fromFile, path, sizeof(fromFile));
        StoreWindow* self = this;
        messageBox(this, "Поставить слой Linux?", "Ставится один раз, дальше включается сам при каждом запуске.", "Поставить|Отмена", DLG_QUESTION,
                   [self](int b) { if (b == 0) store::installRootFrom(self->fromFile); });
    }

    void sync() {
        bool on = linuxpack::rootMounted(), busy = store::progress().what == store::W_ROOT || store::queued("");
        bInstall->visible = busy || !on || store::rootOutdated();
        bInstall->setText(busy ? "Отменить" : on ? "Обновить слой" : "Скачать и поставить");
        copyText(bInstall->icon, busy ? "x" : "download", sizeof(bInstall->icon));
        bFile->visible = !busy && !on;
        bTerm->visible = !busy && on && !bInstall->visible;
        bStop->visible = !busy && on && programs > 0;
        bDrop->visible = !busy && on && !linuxpack::rootBuiltIn();
        int i = list->selected;
        bRemoveApp->visible = i >= 0 && i < list->n && list->shown[i].have[0];
        layout();
        invalidate();
    }

    int noteH() const { return store::lastError()[0] ? NOTE_H + 12 : 0; }

    void layout() override {
        int W = clientW(), H = clientH();
        int x = W - PAD - 20, y = PAD + HERO_H - BTN - 18;
        auto place = [&](Button* b, int w) { if (!b->visible) return; x -= w; b->setRect(Rect(x, y, w, BTN)); x -= 10; };
        place(bInstall, 230); place(bFile, 140); place(bTerm, 180); place(bStop, 150); place(bDrop, 140);
        y = PAD + HERO_H + 18 + noteH();
        tabs->setRect(Rect(PAD, y, imin(W - PAD * 2 - (bRemoveApp->visible ? 140 : 0), 720), TABS_H));
        bRemoveApp->setRect(Rect(W - PAD - 128, y, 128, TABS_H));
        y += TABS_H + 14;
        list->setRect(Rect(PAD, y, W - PAD * 2, H - PAD - y));
    }

    void paintHero(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        store::Progress pr = store::progress();
        bool on = linuxpack::rootMounted(), busy = pr.what == store::W_ROOT;
        Rect r(PAD, PAD, clientW() - PAD * 2, HERO_H);
        p.fillRound(r, RADIUS_L, t.card);
        p.strokeRound(r, RADIUS_L, t.borderPx, t.divider);
        p.iconCentered("app-lxstore", 64, Rect(r.x + 18, r.y, 76, r.h), WHITE);
        int x = r.x + 112, w = r.w - 112 - 20;
        p.fillCircle((float)x + 6, (float)r.y + 35, 6.f, busy ? t.warning : on ? t.success : t.textFaint);
        p.textIn(Rect(x + 22, r.y + 18, w - 22, 34), busy ? "Ставлю слой Linux" : on ? "Слой Linux работает" : "Слой Linux не установлен", F.title, t.text,
                 AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        Line d;
        if (busy) {
            d.size(pr.done).s(" из ").size(pr.total);
            paintBar(p, Rect(x, r.bottom() - 34, r.w - 112 - 280, 8), percent(pr));
        } else if (on) {
            d.s("Debian 13");
            if (u64 b = store::rootBytes()) d.s(" · ").size(b).s(" на диске"); else d.s(" · пришёл с системой");
            if (programs > 0) d.s(" · процессов: ").u((u64)programs); else d.s(" · сейчас ничего не запущено");
        } else {
            d.s("С ним работают программы из Debian, новый Ындекс и VPN.");
            if (store::rootDownload()) d.s(" Скачать нужно ").size(store::rootDownload()).s(", один раз.");
        }
        p.textIn(Rect(x, r.y + 54, w, 22), d.b, F.body, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        paintHero(p);
        if (noteH()) {
            Rect n(PAD, PAD + HERO_H + 12, clientW() - PAD * 2, NOTE_H);
            p.fillRound(n, RADIUS, withAlpha(t.danger, 36));
            p.iconCentered("shield-alert", 18, Rect(n.x + 8, n.y, 32, n.h), t.danger);
            p.textIn(Rect(n.x + 46, n.y, n.w - 60, n.h), store::lastError(), fonts().body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }
        p.fillRound(list->r, RADIUS, t.card);
        p.strokeRound(list->r, RADIUS, t.borderPx, t.divider);
    }

    void onTimer() override {
        Form::onTimer();
        int now = lx::programs();
        u64 v = store::version();
        if (v == seen && now == programs) return;
        seen = v; programs = now;
        list->load(tabs->selected);
        sync();
    }
};
}

Window* launchLxStore(const char* arg) {
    StoreWindow* w = new StoreWindow();
    w->centerOn(nullptr);
    wm::add(w, true);
    if (arg && *arg) w->offerFile(arg);
    return w;
}
}
