// ЫвакОС - окно пакетов: список установленного и проверка пакета перед установкой.
// Пока человек не посмотрел, ни один файл из пакета не попадает на диск.
#include "applist.hpp"
#include "fileutil.hpp"
#include "pkg_fs.hpp"
#include "themes.hpp"
#include "notepad_parts.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/string.h"
#include "../js/app.hpp"

namespace yvak::desk {
namespace {
using namespace pkg;
constexpr int MAX_INSTALLED = 96, HEAD_H = 92, VERDICT_H = 40, FOOT_H = 64, LEFT_W = 320, ROW_H = 30;
constexpr int PAD = 16;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int i = (int)strlen(d); scopy(d + i, s, cap - i); }
void catNum(char* d, u32 v, int cap) {
    char t[12]; int q = 0;
    do { t[q++] = (char)('0' + v % 10); v /= 10; } while (v);
    int i = (int)strlen(d);
    while (q && i < cap - 1) d[i++] = t[--q];
    d[i] = 0;
}
Color levelColor(int lv) {
    const Theme& t = theme();
    return lv == LV_DANGER ? t.danger : lv == LV_WARN ? t.warning : lv == LV_INFO ? t.info : t.success;
}

class ReviewWin : public Form {
public:
    char* blob = nullptr;
    Package pk;
    File* files;
    Finding* finds;
    ListView* fileList;
    ListView* findList;
    TextEditor* view;
    Button* bInstall;
    Button* bCancel;
    CheckBox* cRead = nullptr;
    int curFile = -1;

    ReviewWin(char* data, u32 size) : Form("Проверка пакета", 1100, 720), blob(data) {
        minW = 860; minH = 560;
        files = new File[MAX_FILES];
        finds = new Finding[MAX_FINDINGS];
        pk = Package{};
        pk.files = files;
        pk.findings = finds;
        parse((const u8*)data, size, pk);
        scan(pk);
        ReviewWin* self = this;

        fileList = add(new ListView());
        fileList->rowH = ROW_H;
        fileList->count = [self]() { return self->pk.nfiles; };
        fileList->paintRow = [self](Painter& p, int i, Rect r, bool s, bool h) { self->paintFile(p, i, r, s, h); };
        fileList->onSelect = [self](int i) { self->showFile(i, 0); };

        findList = add(new ListView());
        findList->rowH = 42;
        scopy(findList->emptyText, "Подозрительного не нашлось", sizeof(findList->emptyText));
        findList->count = [self]() { return self->pk.nfindings; };
        findList->paintRow = [self](Painter& p, int i, Rect r, bool s, bool h) { self->paintFinding(p, i, r, s, h); };
        findList->onSelect = [self](int i) { self->showFile(self->pk.findings[i].file, self->pk.findings[i].line); };

        view = add(new TextEditor());
        view->readOnly = true;
        view->lineNumbers = true;
        view->highlightLine = true;
        // Переносим всегда: длинная строка без переноса уходит за край окна, а
        // там как раз и прячут то, ради чего это окно существует.
        view->wrap = true;
        view->padding = 8;
        view->font = font(14, REGULAR, MONO);
        setupCodePalette(view);

        bool danger = pk.worst == LV_DANGER;
        bInstall = add(new Button(pkgIsInstalled(pk.info) ? "Обновить" : "Установить", danger ? BTN_DANGER : BTN_PRIMARY, "download"));
        bInstall->onClick = [self]() { self->install(); };
        bCancel = add(new Button("Отмена", BTN_SECONDARY));
        bCancel->onClick = [self]() { self->close(); };
        if (danger) {
            cRead = add(new CheckBox("Я посмотрел код и доверяю автору"));
            bInstall->enabled = false;
            cRead->onChange = [self]() { self->bInstall->enabled = self->cRead->on; self->invalidate(); };
        }
        showFile(firstInteresting(), 0);
        fileList->selected = curFile;
        layout();
    }

    ~ReviewWin() override {
        delete[] files;
        delete[] finds;
        freeBytes(blob);
    }

    int firstInteresting() const {
        if (pk.nfindings) return pk.findings[0].file;
        for (int i = 0; i < pk.nfiles; ++i) if (hasExt(pk.files[i].path, ".js")) return i;
        return 0;
    }

    void layout() override {
        int w = clientW(), h = clientH(), top = HEAD_H + VERDICT_H;
        int mid = top + (h - top - FOOT_H) * 45 / 100;
        fileList->r = Rect(0, top + 26, LEFT_W, mid - top - 26);
        findList->r = Rect(0, mid + 26, LEFT_W, h - FOOT_H - mid - 26);
        view->setRect(Rect(LEFT_W, top, w - LEFT_W, h - top - FOOT_H));
        bInstall->r = Rect(w - PAD - 180, h - FOOT_H + 12, 180, 42);
        bCancel->r = Rect(w - PAD - 180 - 12 - 110, h - FOOT_H + 12, 110, 42);
        if (cRead) cRead->r = Rect(PAD, h - FOOT_H + 12, 360, 40);
        invalidate();
    }

    void showFile(int i, int line) {
        if (i < 0 || i >= pk.nfiles) return;
        const File& f = pk.files[i];
        if (i != curFile) {
            curFile = i;
            fileList->selected = i;
            if (f.text) {
                view->setText((const char*)pk.data + f.off, (int)f.size);
                HighlightFn hl = npLangAt(npLangFor(f.path))->highlight;
                if (hl) view->highlighter = hl;
                else view->highlighter = nullptr;
            } else {
                char m[96];
                scopy(m, "Двоичный файл, ", sizeof(m));
                catNum(m, f.size, sizeof(m));
                scat(m, " байт. Показать его как текст нельзя.", sizeof(m));
                view->setText(m, (int)strlen(m));
                view->highlighter = nullptr;
            }
            view->modified = false;
        }
        if (line > 0) { view->gotoLine(line); view->scrollToCaret(); }
        invalidate();
    }

    void install() {
        char err[96];
        if (!pkgInstall(pk, err, sizeof(err))) {
            messageBox(this, "Пакет не установился", err, "ОК", DLG_ERROR, nullptr);
            return;
        }
        if (pk.info.type == T_THEME) themesRefresh();
        char msg[120];
        scopy(msg, pk.info.name, sizeof(msg));
        scat(msg, pk.info.type == T_APP ? " появилось в Пуске." : pk.info.type == T_THEME ? " появилась в Настройках." : " запустится при следующем входе.", sizeof(msg));
        notify("Пакет установлен", msg, "download", N_OK);
        close();
    }

    void paintFile(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        if (sel || hov) p.fill(r, sel ? t.selected : t.hover);
        const File& f = pk.files[i];
        int worst = LV_NONE;
        for (int k = 0; k < pk.nfindings; ++k) if (pk.findings[k].file == i && pk.findings[k].level > worst) worst = pk.findings[k].level;
        p.icon(f.text ? "file-text" : "file", 16, r.x + PAD, r.y + 7, t.text);
        p.textIn(Rect(r.x + 42, r.y, r.w - 70, r.h), f.path, F.small, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (worst > LV_INFO) p.fillRound(Rect(r.right() - 20, r.y + 11, 8, 8), 4, levelColor(worst));
    }

    void paintFinding(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        if (sel || hov) p.fill(r, sel ? t.selected : t.hover);
        const Finding& f = pk.findings[i];
        p.fillRound(Rect(r.x + PAD, r.y + 8, 8, 8), 4, levelColor(f.level));
        p.textIn(Rect(r.x + 32, r.y + 2, r.w - 40, 20), f.what, F.small, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        char at[200];
        scopy(at, pk.files[f.file].path, sizeof(at));
        if (f.line) { scat(at, ", строка ", sizeof(at)); catNum(at, (u32)f.line, sizeof(at)); }
        p.textIn(Rect(r.x + 32, r.y + 21, r.w - 40, 18), at, F.caption, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int w = clientW(), h = clientH();
        p.text(PAD, 12, pk.info.name, F.title, t.text);
        char sub[200];
        scopy(sub, typeName(pk.info.type), sizeof(sub));
        if (pk.info.version[0]) { scat(sub, ", версия ", sizeof(sub)); scat(sub, pk.info.version, sizeof(sub)); }
        if (pk.info.author[0]) { scat(sub, ", автор: ", sizeof(sub)); scat(sub, pk.info.author, sizeof(sub)); }
        p.text(PAD, 44, sub, F.small, t.textDim);
        p.textIn(Rect(PAD, 62, w - PAD * 2, 22), pk.info.desc, F.small, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);

        Rect v(0, HEAD_H, w, VERDICT_H);
        Color c = levelColor(pk.worst);
        p.fill(v, withAlpha(c, 50));
        p.fill(Rect(0, v.y, 4, v.h), c);
        const char* verdict = pk.worst == LV_DANGER ? "Есть опасные места: внимательно посмотрите на них, прежде чем ставить."
                            : pk.worst == LV_WARN ? "Есть места, на которые стоит взглянуть."
                            : "Явно подозрительного нет. Гарантии это не даёт: ставьте пакеты от тех, кому доверяете.";
        p.textIn(Rect(PAD, v.y, w - PAD * 2, v.h), verdict, F.bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);

        int top = HEAD_H + VERDICT_H;
        int mid = top + (h - top - FOOT_H) * 45 / 100;
        p.textIn(Rect(PAD, top, LEFT_W, 26), "Файлы", F.bold, t.textDim, AL_LEFT | AL_VCENTER);
        p.textIn(Rect(PAD, mid, LEFT_W, 26), "Что нашла проверка", F.bold, t.textDim, AL_LEFT | AL_VCENTER);
        p.fill(Rect(LEFT_W - 1, top, 1, h - top - FOOT_H), withAlpha(t.ink, 70));
        p.fill(Rect(0, h - FOOT_H, w, 1), withAlpha(t.ink, 70));
    }
};

// Каталог: то, что едет с системой в /usr/share/yvakos/apps. Ставится в ~/Приложения
// одной кнопкой. Сетевой источник появится, когда будет где держать пакеты.
constexpr const char* CATALOG_DIR = "/usr/share/yvakos/apps";
constexpr int MAX_CATALOG = 32;
struct CatItem { char path[200]; char name[96]; char icon[32]; char version[16]; bool installed; };

// app.ini: строки "ключ=значение", нужны имя, значок и версия.
void iniValue(const char* text, int len, const char* key, char* out, int cap) {
    int kl = (int)strlen(key);
    for (int i = 0; i < len;) {
        int e = i; while (e < len && text[e] != '\n') ++e;
        if (e - i > kl && !strncmp(text + i, key, kl) && text[i + kl] == '=') {
            int k = 0;
            for (int j = i + kl + 1; j < e && text[j] != '\r' && k < cap - 1; ++j) out[k++] = text[j];
            out[k] = 0;
            return;
        }
        i = e + 1;
    }
}

int loadCatalog(CatItem* out, int cap) {
    fs::Node* d = fs::resolve(CATALOG_DIR, nullptr);
    if (!d || !d->isDir) return 0;
    fs::list(d);
    js::InstalledApp have[32];
    int nh = js::installedApps(have, 32);
    int n = 0;
    for (fs::Node* c = d->firstChild; c && n < cap; c = c->nextSibling) {
        if (!c->isDir || !js::isAppPath(c->name)) continue;
        CatItem& it = out[n];
        fs::pathOf(c, it.path, sizeof(it.path));
        scopy(it.name, c->name, sizeof(it.name));
        scopy(it.icon, "app-window", sizeof(it.icon));
        it.version[0] = 0;
        if (fs::Node* ini = fs::find(c, "app.ini")) {
            int len = 0;
            if (char* txt = readAll(ini, &len)) {
                iniValue(txt, len, "name", it.name, sizeof(it.name));
                iniValue(txt, len, "icon", it.icon, sizeof(it.icon));
                iniValue(txt, len, "version", it.version, sizeof(it.version));
                freeBytes(txt);
            }
        }
        it.installed = false;
        for (int k = 0; k < nh; ++k) {
            const char* slash = have[k].path;
            for (const char* q = have[k].path; *q; ++q) if (*q == '/') slash = q + 1;
            if (!strcmp(slash, c->name)) it.installed = true;
        }
        ++n;
    }
    return n;
}

class PackagesWin : public Form {
public:
    PkgInstalled* items;
    int n = 0;
    CatItem cat[MAX_CATALOG];
    int ncat = 0;
    ListView* list;
    Segmented* tabs;
    Button* bOpen;
    Button* bRemove;
    Button* bInstall;

    bool catalog() const { return tabs->selected == 1; }
    int rows() const { return catalog() ? ncat : n; }

    PackagesWin() : Form("Пакеты", 640, 560) {
        minW = 480; minH = 360;
        items = new PkgInstalled[MAX_INSTALLED];
        PackagesWin* self = this;
        tabs = add(new Segmented());
        tabs->add("Установлено"); tabs->add("Каталог");
        tabs->onChange = [self](int) { self->refresh(); self->layout(); };
        list = add(new ListView());
        list->rowH = 52;
        scopy(list->emptyText, "Пока ничего не установлено", sizeof(list->emptyText));
        scopy(list->emptyIcon, "archive", sizeof(list->emptyIcon));
        list->count = [self]() { return self->rows(); };
        list->paintRow = [self](Painter& p, int i, Rect r, bool s, bool h) { if (self->catalog()) self->paintCat(p, i, r, s, h); else self->paintRow(p, i, r, s, h); };
        list->onSelect = [self](int) { self->bRemove->enabled = self->bInstall->enabled = true; self->invalidate(); };
        list->onActivate = [self](int) { if (self->catalog()) self->installSelected(); };
        bInstall = add(new Button("Установить", BTN_PRIMARY, "download"));
        bInstall->enabled = false;
        bInstall->onClick = [self]() { self->installSelected(); };
        bOpen = add(new Button("Установить из файла", BTN_PRIMARY, "download"));
        bOpen->onClick = [self]() {
            fileDialog(self, FD_OPEN, "Открыть пакет", nullptr, nullptr, [](const char* p) { launch("packages", p); });
        };
        bRemove = add(new Button("Удалить", BTN_DANGER, "trash-2"));
        bRemove->enabled = false;
        bRemove->onClick = [self]() { self->removeSelected(); };
        refresh();
        layout();
    }
    ~PackagesWin() override { delete[] items; }

    void refresh() {
        n = pkgList(items, MAX_INSTALLED);
        ncat = loadCatalog(cat, MAX_CATALOG);
        scopy(list->emptyText, catalog() ? "Каталог пуст" : "Пока ничего не установлено", sizeof(list->emptyText));
        list->reset();
        bRemove->enabled = bInstall->enabled = false;
    }

    void layout() override {
        int w = clientW(), h = clientH();
        tabs->r = Rect(PAD, 12, w - PAD * 2, 38);
        list->r = Rect(0, 62, w, h - 66 - 62);
        bOpen->r = Rect(w - PAD - 230, h - 54, 230, 42);
        bRemove->r = Rect(PAD, h - 54, 130, 42);
        bInstall->r = Rect(w - PAD - 180, h - 54, 180, 42);
        bOpen->visible = bRemove->visible = !catalog();
        bInstall->visible = catalog();
        invalidate();
    }

    void installSelected() {
        int i = list->selected;
        if (!catalog() || i < 0 || i >= ncat) return;
        char nm[96];
        if (js::installApp(cat[i].path, nm, sizeof(nm))) notify("Приложение установлено", "Оно в Пуске, в \"Моих приложениях\".", "download", N_OK);
        else notify("Не установилось", "Не получилось скопировать в ~/Приложения.", "shield-alert", N_WARN);
        refresh();
    }

    void paintCat(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        if (sel || hov) p.fill(r, sel ? t.selected : t.hover);
        p.icon(cat[i].icon, 32, r.x + PAD, r.y + 10);
        p.textIn(Rect(r.x + 60, r.y + 6, r.w - 200, 22), cat[i].name, F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        char sub[64]; scopy(sub, "Приложение", sizeof(sub));
        if (cat[i].version[0]) { scat(sub, ", версия ", sizeof(sub)); scat(sub, cat[i].version, sizeof(sub)); }
        p.textIn(Rect(r.x + 60, r.y + 27, r.w - 200, 18), sub, F.caption, t.textDim, AL_LEFT | AL_VCENTER);
        if (cat[i].installed) p.textIn(Rect(r.right() - 150, r.y, 134, r.h), "установлено", F.small, t.success, AL_RIGHT | AL_VCENTER);
    }

    void removeSelected() {
        int i = list->selected;
        if (i < 0 || i >= n) return;
        PackagesWin* self = this;
        char msg[160];
        scopy(msg, "Удалить ", sizeof(msg));
        scat(msg, items[i].name, sizeof(msg));
        scat(msg, "?", sizeof(msg));
        messageBox(this, "Пакеты", msg, "Удалить|Отмена", DLG_QUESTION, [self, i](int r) {
            if (r != 0) return;
            pkgRemove(self->items[i].path);
            themesRefresh();
            self->refresh();
        });
    }

    void paintRow(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        if (sel || hov) p.fill(r, sel ? t.selected : t.hover);
        static const char* const ICONS[T_COUNT] = { "app-window", "palette", "layout-grid", "braces" };
        p.icon(ICONS[items[i].type], 20, r.x + PAD, r.y + 16, t.text);
        p.textIn(Rect(r.x + 52, r.y + 6, r.w - 60, 22), items[i].name, F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(r.x + 52, r.y + 27, r.w - 60, 18), typeName(items[i].type), F.caption, t.textDim, AL_LEFT | AL_VCENTER);
    }
};
}

Window* launchPackages(const char* arg) {
    if (!arg || !arg[0]) {
        PackagesWin* w = new PackagesWin();
        w->centerOn(nullptr);
        wm::add(w, true);
        return w;
    }
    fs::Node* f = fs::resolve(arg, nullptr);
    int len = 0;
    char* data = f && !f->isDir ? readAll(f, &len) : nullptr;
    if (!data) { notify("Пакет не открылся", "Файл не читается.", "shield-alert", N_WARN); return nullptr; }
    // Разбираю до окна: битому пакету окно проверки показать нечего.
    File* probeFiles = new File[MAX_FILES];
    Finding* probeFinds = new Finding[MAX_FINDINGS];
    Package p{};
    p.files = probeFiles;
    p.findings = probeFinds;
    const char* err = parse((const u8*)data, (u32)len, p);
    delete[] probeFiles;
    delete[] probeFinds;
    if (err) {
        freeBytes(data);
        notify("Пакет не открылся", err, "shield-alert", N_WARN);
        return nullptr;
    }
    ReviewWin* w = new ReviewWin(data, (u32)len);
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}
}
