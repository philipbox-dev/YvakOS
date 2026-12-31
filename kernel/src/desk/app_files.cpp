// ЫвакОС - Файлы: проводник.
#include "safe.hpp"
#include "backups.hpp"
#include "versions.hpp"
#include "../ui/locale.hpp"
#include "applist.hpp"
#include "network.hpp"
#include "../audio/audio.hpp"
#include "pkg_fs.hpp"
#include "archive.hpp"
#include "fileutil.hpp"
#include "fileundo.hpp"
#include "quicklook.hpp"
#include "../apps/shell.hpp"
#include "../drivers/keyboard.hpp"
#include "../ui/dialogs.hpp"
#include "../ui/image.hpp"
#include "../fs/mount.hpp"
#include "../drivers/blk.hpp"
#include "../lib/string.h"
#include "../js/app.hpp"
#include "files_tabbar.hpp"
#include "files_thumbs.hpp"
#include "fileclip.hpp"
#include "copyjob.hpp"
#include "files_info.hpp"
#include "files_crumbs.hpp"
#include "files_marks.hpp"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

u32 lowerCp(u32 c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c == 0x401) return 0x451;
    return c;
}
bool containsCi(const char* hay, const char* nd) {
    if (!nd[0]) return true;
    int hl = (int)strlen(hay), nl = (int)strlen(nd);
    for (int i = 0; i < hl; i = utf8Next(hay, hl, i)) {
        int a = i, b = 0;
        while (b < nl && a < hl) {
            u32 ca, cb;
            int na = utf8Decode(hay + a, hl - a, ca), nb = utf8Decode(nd + b, nl - b, cb);
            if (lowerCp(ca) != lowerCp(cb)) break;
            a += na; b += nb;
        }
        if (b >= nl) return true;
    }
    return false;
}
int cmpName(const char* a, const char* b) {
    for (;;) {
        u32 ca = 0, cb = 0;
        if (!*a || !*b) return (int)(u8)*a - (int)(u8)*b;
        a += utf8Decode(a, -1, ca); b += utf8Decode(b, -1, cb);
        ca = lowerCp(ca); cb = lowerCp(cb);
        if (ca == 0x451) ca = 0x435 + 0;
        if (cb == 0x451) cb = 0x435;
        if (ca != cb) return ca < cb ? -1 : 1;
    }
}

class Files : public Form {
public:
    fs::Node* dir;
    fs::Node* hist[64];
    int nh = 0, hpos = -1;
    fs::Node* items[1024];
    int n = 0;
    int sortCol = 0;
    bool sortDesc = false;
    bool grid = false;
    u64 seenSeq = 0;

    Button *bBack, *bFwd, *bUp, *bNewDir, *bNewFile, *bView, *bTrashEmpty, *bEject;
    TextField* path;
    TextField* search;
    NavList* places;
    bool showCard = true;
    fs::Node* placeNodes[24];
    int placeMount[24];
    int nplaces = 0, nbase = 0;
    u32 mountSig = 0;

    bool pc = false;
    part::Part parts[part::MAX_PARTS];
    int nparts = 0;
    struct PcCard { Rect r; int mount; int part; Rect eject; };
    PcCard cards[part::MAX_PARTS];
    int ncards = 0, pcHover = -1, pcScroll = 0;
    ListView* list;
    int gridHover = -1, gridScroll = 0;

    FileTabs tabs;
    TabBar bar;
    // Закрытые вкладки: Ctrl+Shift+T возвращает последнюю.
    static constexpr int CLOSED_MAX = 10;
    FileTab closed[CLOSED_MAX];
    int nclosed = 0;

    CrumbBar* crumbs;
    bool editPath = false;      // путь показан строкой ввода, а не крошками

    FileMarks marks;            // выделенные строки; list->selected - та, где курсор
    int pendingSingle = -1;
    // Рамка мышью в сетке: откуда тянут, в точках содержимого.
    bool band = false;
    int bandX0 = 0, bandY0 = 0, bandX1 = 0, bandY1 = 0;

    // Вторая панель (F3): своя папка и список, без вкладок и сетки. Активная панель
    // обведена; F5 и F6 копируют и переносят выделенное из активной в другую.
    bool split = false, sideActive = false;
    fs::Node* sDir = nullptr;
    fs::Node* sItems[1024];
    int sn = 0;
    bool sUp = false;           // первая строка "..": папка выше
    u64 sSeen = 0;
    ListView* sList;
    Button* bSplit;

    int gDragIdx = -1, gDragX = 0, gDragY = 0;
    int dropRow = -1, dropPlace = -1;
    bool dropHere = false;

    Files(const char* start) : Form("Файлы", 1040, 640) {
        minW = 640; minH = 380;
        Files* self = this;
        bBack = add(new Button("", BTN_ICON, "arrow-left"));
        bFwd = add(new Button("", BTN_ICON, "arrow-right"));
        bUp = add(new Button("", BTN_ICON, "arrow-up"));
        bBack->onClick = [self]() { self->back(); };
        bFwd->onClick = [self]() { self->forward(); };
        bUp->onClick = [self]() { if (self->dir->parent) self->go(self->dir->parent); };
        path = add(new TextField(""));
        scopy(path->icon, "hard-drive", 32);
        path->visible = false;
        path->onKeyHook = [self](const KeyEvent& e) {
            if (!e.down || e.key != keyboard::K_ESC) return false;
            self->endEdit();
            return true;
        };
        crumbs = add(new CrumbBar());
        crumbs->onGo = [self](fs::Node* d, bool tab) { if (tab) self->newTab(d); else self->go(d); };
        crumbs->onEdit = [self]() { self->startEdit(); };
        crumbs->onContext = [self](fs::Node* d, int x, int y) { self->crumbMenu(d, x, y); };
        path->onEnter = [self]() {
            const char* v = self->path->value();
            if ((v[0] == '\\' && v[1] == '\\') || !strncmp(v, "smb://", 6)) { launchNetwork(v); self->endEdit(); return; }
            fs::Node* d = fs::resolve(self->path->value(), nullptr);
            if (d && d->isDir) { self->endEdit(); self->go(d); }
            else if (d) openFile(d);
            else messageBox(self, "Нет такого пути", "Папки разделяются знаком \"/\".", "ОК", DLG_WARN, nullptr);
        };
        search = add(new TextField("Поиск в папке"));
        scopy(search->icon, "search", 32);
        search->onChange = [self]() { self->refresh(); };
        bNewDir = add(new Button("Папка", BTN_PRIMARY, "folder-plus"));
        bNewDir->onClick = [self]() { self->newItem(true); };
        bNewFile = add(new Button("Файл", BTN_SECONDARY, "file-plus"));
        bNewFile->onClick = [self]() { self->newItem(false); };
        bSplit = add(new Button("", BTN_ICON, "columns-2"));
        bSplit->onClick = [self]() { self->toggleSplit(); };
        bView = add(new Button("", BTN_ICON, "layout-grid"));
        bView->onClick = [self]() { self->setGrid(!self->grid); };
        grid = cfgInt("files.grid", 0) != 0;
        bView->checked = grid;
        bar.canDetach = true;
        bar.label = [self](int i, char* b, int cap) { self->tabLabel(i, b, cap); };
        bar.icon = [self](int i) { return self->folderIcon(i == self->tabs.cur ? self->dir : (fs::Node*)self->tabs.tab[i].dir); };
        bTrashEmpty = add(new Button("Очистить корзину", BTN_DANGER, "trash-2"));
        bTrashEmpty->onClick = [self]() { self->emptyTrash(); };
        bEject = add(new Button("Извлечь", BTN_SECONDARY, "usb"));
        bEject->onClick = [self]() { if (safeOf(self->dir) >= 0) self->closeSafe(self->dir); else self->ejectMount(mount::find(self->dir)); };

        places = add(new NavList());
        places->itemH = 38;
        rebuildDevices();
        places->onSelect = [self](int i) {
            int k = self->navToPlace(i);
            if (k < 0) return;
            if (self->placeMount[k] == PLACE_NET) { launchNetwork(""); self->places->selected = -1; self->places->invalidate(); }
            else if (!self->placeNodes[k]) self->showPc();
            else if (keyboard::mods() & keyboard::M_CTRL) self->newTab(self->placeNodes[k]);
            else self->go(self->placeNodes[k]);
        };
        places->onButton = [self](int i, int b, int x, int y) { self->placeButton(i, b, x, y); };

        list = add(new ListView());
        list->rowH = 38;
        list->headerH = 36;
        scopy(list->emptyText, "Папка пуста", 96);
        scopy(list->emptyIcon, "folder-open", 32);
        scopy(list->emptySub, "Перетащите сюда файлы или создайте новый", 128);
        list->count = [self]() { return self->n; };
        list->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->paintRow(p, i, r, sel, hov); };
        list->paintHeader = [self](Painter& p, Rect r) { self->paintHeader(p, r); };
        list->onHeaderClick = [self](int x) { self->headerClick(x); };
        list->onActivate = [self](int i) {
            bool ctrl = keyboard::mods() & keyboard::M_CTRL;
            self->pendingSingle = -1;
            if (ctrl && i >= 0 && i < self->n && self->items[i]->isDir) self->newTab(self->items[i]);
            else self->open(i);
        };
        list->onContext = [self](int i, int x, int y) { self->context(i, x, y); };
        list->onKeyExtra = [self](const KeyEvent& e) { return self->listKey(e); };
        list->onDragStart = [self](int i) { self->startDrag(i); };
        list->onPress = [self](int i, int button) { self->press(i, button); };
        list->onRelease = [self](int) { self->release(); };
        list->onSelect = [self](int i) {
            self->sideActive = false;
            if (!self->list->inPress) {
                if (keyboard::mods() & keyboard::M_SHIFT) self->marks.range(i, false);
                else self->marks.single(i);
            }
            self->invalidate();
        };

        sList = add(new ListView());
        sList->rowH = 38;
        sList->headerH = 36;
        sList->visible = false;
        scopy(sList->emptyText, "Папка пуста", 96);
        sList->count = [self]() { return self->sn; };
        sList->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->sidePaintRow(p, i, r, sel, hov); };
        sList->paintHeader = [self](Painter& p, Rect r) { self->sidePaintHeader(p, r); };
        sList->onActivate = [self](int i) { self->sideOpen(i); };
        sList->onSelect = [self](int) { self->sideActive = true; self->invalidate(); };
        sList->onKeyExtra = [self](const KeyEvent& e) { return self->sideKey(e); };
        sList->onDragStart = [self](int i) { self->sideStartDrag(i); };

        fs::Node* sd = start ? fs::resolve(start, nullptr) : nullptr;
        if (sd && !sd->isDir) sd = sd->parent;
        dir = nullptr;
        go(sd ? sd : homeDir());
        tabs.open(dir);
        stash();
        setTimer(500);
        layout();
        setFocus(list);
    }

    // Постоянные места. Любое, кроме домашней папки, можно скрыть из меню по правой
    // кнопке: маска скрытых лежит в настройке files.hidden, бит по номеру в BASE.
    struct BasePlace { const char* label; const char* icon; const char* dir; };
    static constexpr BasePlace BASE[] = {
        { "Домашняя", "house", nullptr }, { "Рабочий стол", "monitor", "Desktop" },
        { "Документы", "file-text", "Документы" }, { "Загрузки", "download", "Загрузки" },
        { "Картинки", "image", "Картинки" }, { "Музыка", "music", "Музыка" },
        { "Весь диск", "hard-drive", "/" }, { "Корзина", "trash-2", "trash" },
    };
    static constexpr int PLACE_NET = -2;      // не место, а окно подключения к сетевой папке
    static constexpr int NBASE = sizeof(BASE) / sizeof(BASE[0]);
    int basePlace[24];   // номер в BASE для каждого места, -1 у устройств

    void addBasePlaces() {
        int hidden = cfgInt("files.hidden", 0);
        for (int b = 0; b < NBASE; ++b) {
            if (b && (hidden & (1 << b))) continue;
            const char* d = BASE[b].dir;
            fs::Node* nd = !d ? homeDir() : !strcmp(d, "/") ? fs::root() : !strcmp(d, "trash") ? trashDir() : userDir(d);
            int before = nplaces;
            addPlace(BASE[b].label, BASE[b].icon, nd);
            if (nplaces > before) basePlace[before] = b;
        }
        nbase = nplaces;
    }

    void placeButton(int i, int button, int x, int y) {
        int k = navToPlace(i);
        if (k < 0 || !placeNodes[k]) return;
        fs::Node* nd = placeNodes[k];
        if (button == BTN_MIDDLE) { newTab(nd); return; }
        bool removable = placeMount[k] >= 0 && mount::at(placeMount[k]) && mount::at(placeMount[k])->removable;
        int b = k < nbase ? basePlace[k] : -1;
        MenuItem mi[] = {
            { "Открыть", "folder-open", nullptr, 1, false, false },
            { "Открыть в новой вкладке", "square-plus", nullptr, 2, false, false },
            { "Открыть в новом окне", "external-link", nullptr, 3, false, false },
            { "Терминал здесь", "terminal", nullptr, 4, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Копировать путь", "link", nullptr, 5, false, false },
            { "Свойства", "info", nullptr, 6, false, false },
            { !removable ? nullptr : mount::at(placeMount[k])->remote ? "Отключить" : "Извлечь", "usb", nullptr, 7, false, false },
            { safeOf(nd) >= 0 ? "Закрыть сейф" : nullptr, "lock-keyhole", nullptr, 10, false, false },
            { b > 0 ? "Скрыть из списка" : nullptr, "eye-off", nullptr, 8, false, false },
            { cfgInt("files.hidden", 0) ? "Показать все места" : nullptr, "eye", nullptr, 9, false, false },
        };
        MenuItem out[12]; int c = 0;
        for (auto& m : mi) if (m.text || !m.id) out[c++] = m;
        Files* self = this;
        int mnt = placeMount[k];
        Point sp = toScreen(x, y);
        showMenu(this, sp.x, sp.y, out, c, [self, nd, mnt, b](int id) {
            char p[256];
            switch (id) {
                case 1: self->go(nd); break;
                case 2: self->newTab(nd); break;
                case 3: fs::pathOf(nd, p, sizeof(p)); launchFiles(p); break;
                case 4: fs::pathOf(nd, p, sizeof(p)); terminalAt(p); break;
                case 5: copyPathOf(nd); break;
                case 6: showProperties(self, nd); break;
                case 7: self->ejectMount(mnt); break;
                case 10: self->closeSafe(nd); break;
                case 8: setCfgInt("files.hidden", cfgInt("files.hidden", 0) | (1 << b)); self->rebuildDevices(); break;
                case 9: setCfgInt("files.hidden", 0); self->rebuildDevices(); break;
            }
        });
    }

    void addPlace(const char* label, const char* icon, fs::Node* nd, int mnt = -1, bool allowNull = false) {
        if ((!nd && !allowNull) || nplaces >= 24) return;
        places->add(label, icon);
        placeNodes[nplaces] = nd;
        placeMount[nplaces] = mnt;
        ++nplaces;
    }

    int navToPlace(int i) {
        int k = 0;
        for (int j = 0; j < places->n; ++j) {
            if (places->items[j].header) continue;
            if (j == i) return k;
            ++k;
        }
        return -1;
    }
    int placeToNav(int k) {
        int c = 0;
        for (int j = 0; j < places->n; ++j) {
            if (places->items[j].header) continue;
            if (c == k) return j;
            ++c;
        }
        return -1;
    }

    static u32 currentMountSig() {
        u32 h = 2166136261u;
        for (int i = 0; i < mount::count(); ++i) {
            const mount::Mounted* m = mount::at(i);
            h = (h ^ (u32)(m ? (u64)m->root : 0)) * 16777619u;
        }
        return (h ^ safeSig()) * 16777619u;
    }

    void rebuildDevices() {
        places->n = 0; nplaces = 0;
        int sel = places->selected;
        addBasePlaces();
        places->add("Устройства", nullptr, true);
        addPlace("Этот компьютер", "monitor", nullptr, -1, true);
        for (int i = 0; i < mount::count(); ++i) {
            const mount::Mounted* m = mount::at(i);
            if (m) addPlace(m->name, m->remote ? "network" : m->removable ? "usb" : "hard-drive", m->root, i);
        }
        for (int i = 0; i < safeCount(); ++i) if (fs::Node* s = safeRoot(i)) addPlace(s->name, "lock-keyhole", s);
        addPlace("Сетевые папки", "network", nullptr, PLACE_NET, true);
        mountSig = currentMountSig();
        places->selected = sel < places->n ? sel : -1;
        places->invalidate();
    }

    void closeSafe(fs::Node* n) {
        int i = safeOf(n);
        char p[256];
        for (fs::Node* d = n; d && safeOf(d) == i; d = d->parent) n = d;
        fs::pathOf(n, p, sizeof(p));
        if (i < 0) return;
        if (safeOf(dir) == i) go(homeDir());
        safeStart(SAFE_CLOSE, p, nullptr);       // не вышло - поток скажет уведомлением
    }
    void ejectMount(int mi) {
        const mount::Mounted* m = mount::at(mi);
        if (!m) return;
        char msg[160]; scopy(msg, "\"", 160); int l = (int)strlen(msg); scopy(msg + l, m->name, 160 - l);
        const bool remote = m->remote;
        l = (int)strlen(msg); scopy(msg + l, remote ? "\" больше не подключена." : "\" можно вынимать.", 160 - l);
        bool here = mount::find(dir) == mi;
        mount::eject(mi);
        if (here) go(homeDir());
        rebuildDevices();
        notify(remote ? "Папка отключена" : "Устройство извлечено", msg, remote ? "app-files" : "app-usb", N_OK);
        if (pc) showPc();
    }

    void showPc() {
        pc = true;
        nparts = mount::allParts(parts, part::MAX_PARTS);
        setTitle("Этот компьютер - Файлы");
        path->setText("Этот компьютер");
        crumbs->setPlain("Этот компьютер", "monitor");
        places->selected = placeToNav(nbase);
        pcScroll = 0;
        layout();
        invalidate();
    }

    int mountOfPart(const part::Part& p) {
        for (int i = 0; i < mount::count(); ++i) {
            const mount::Mounted* m = mount::at(i);
            if (m && m->dev == p.dev && m->partIndex == p.index) return i;
        }
        return -1;
    }

    void paintPc(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Rect c = contentR();
        Painter::State st = p.save();
        p.clipRect(c);
        int y = c.y + 18 - pcScroll;
        p.text(c.x + 22, y, "Диски и устройства", F.headerBold, t.text);
        y += 56;
        ncards = 0;
        int cw = imin(420, (c.w - 22 * 2 - 18) / 2);
        if (cw < 300) cw = c.w - 44;
        int cols = imax(1, (c.w - 44 + 18) / (cw + 18));
        for (int d = 0; d < blk::MAX_DEV; ++d) {
            blk::Info inf = blk::info(d);
            if (!inf.present) continue;

            char sz[24]; sizeText(inf.sectors * 512, sz);
            char hdr[128]; int k = 0;
            for (const char* q = inf.model[0] ? inf.model : "Диск"; *q && k < 80; ++q) hdr[k++] = *q;
            hdr[k] = 0;
            p.icon(inf.kind == blk::K_USB ? "usb" : "hard-drive", 18, c.x + 22, y + 3, t.textDim);
            int ex = p.text(c.x + 48, y, hdr, F.sub, t.text);
            char sub[96]; k = 0;
            for (const char* q = "  ·  "; *q; ++q) sub[k++] = *q;
            for (const char* q = blk::kindName(inf.kind); *q; ++q) sub[k++] = *q;
            for (const char* q = "  ·  "; *q; ++q) sub[k++] = *q;
            for (const char* q = sz; *q; ++q) sub[k++] = *q;
            for (const char* q = "  ·  "; *q; ++q) sub[k++] = *q;
            for (const char* q = part::tableName(d); *q && k < 90; ++q) sub[k++] = *q;
            if (d == blk::systemDev()) for (const char* q = "  ·  системный"; *q && k < 94; ++q) sub[k++] = *q;
            sub[k] = 0;
            p.text(ex, y + 3, sub, F.small, t.textDim);
            y += 34;
            int col = 0, rowY = y;
            bool any = false;
            for (int i = 0; i < nparts; ++i) {
                const part::Part& pt = parts[i];
                if (pt.dev != d) continue;
                any = true;
                Rect r(c.x + 22 + col * (cw + 18), rowY, cw, 96);
                int mi = mountOfPart(pt);
                bool hov = ncards == pcHover;
                p.fillRound(r.offset(hov ? 6 : 4, hov ? 6 : 4), RADIUS, t.hardShadow);
                p.fillRound(r, RADIUS, t.card);
                p.strokeRound(r, RADIUS, hov ? 3.0f : 2.0f, t.ink);
                const mount::Mounted* m = mount::at(mi);
                const char* title = m ? m->name : pt.yvak ? "ЫвакОС (раздел YVAK)" : pt.esp ? "Загрузчик (EFI)" : "Раздел";
                Rect ib(r.x + 14, r.y + 14, 40, 40);
                p.fillRound(ib, 9, pt.yvak ? t.accent : m ? rgb(0xF2B229) : t.hover);
                p.strokeRound(ib, 9, 2, t.ink);
                p.iconCentered(pt.yvak ? "house" : (inf.kind == blk::K_USB ? "usb" : "hard-drive"), 20, ib, rgb(0x161B26));
                p.textIn(Rect(r.x + 66, r.y + 12, r.w - 80, 22), title, F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
                char info[96]; k = 0;
                for (const char* q = vol::fsName(pt.fs); *q; ++q) info[k++] = *q;
                char psz[24]; sizeText(pt.count * 512, psz);
                for (const char* q = "  ·  "; *q; ++q) info[k++] = *q;
                for (const char* q = psz; *q; ++q) info[k++] = *q;
                if (!m && !pt.yvak && !pt.esp && pt.fs == vol::FS_UNKNOWN)
                    for (const char* q = "  ·  пока не читается"; *q && k < 92; ++q) info[k++] = *q;
                info[k] = 0;
                p.textIn(Rect(r.x + 66, r.y + 34, r.w - 80, 20), info, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);

                u64 total = 0, freeB = 0;
                if (m) { total = m->v->totalBytes(); freeB = m->v->freeBytes(); }
                else if (pt.yvak) { const fs::Stats& s2 = diskStats(); total = s2.persistCap; freeB = total > s2.persistBytes ? total - s2.persistBytes : 0; }
                Rect bar(r.x + 14, r.y + 64, r.w - 28, 12);
                p.fillRound(bar, 6, t.window);
                if (total) {
                    int pct = (int)((total - freeB) * 100 / total);
                    p.fillRound(Rect(bar.x, bar.y, imax(12, bar.w * pct / 100), 12), 6, pct > 90 ? t.danger : t.accent);
                    char a[24], b2[24], line[80]; sizeText(freeB, a); sizeText(total, b2);
                    scopy(line, "свободно ", 80); int l = (int)strlen(line); scopy(line + l, a, 80 - l); l = (int)strlen(line); scopy(line + l, " из ", 80 - l); l = (int)strlen(line); scopy(line + l, b2, 80 - l);
                    p.textIn(Rect(r.x + 14, r.y + 76, r.w - 28, 18), line, F.caption, t.textFaint, AL_RIGHT | AL_VCENTER);
                }
                p.strokeRound(bar, 6, 2, t.ink);
                Rect ej;
                if (m && m->removable) {
                    ej = Rect(r.right() - 40, r.y + 12, 28, 28);
                    p.fillRound(ej, 6, t.window);
                    p.strokeRound(ej, 6, 1.5f, t.ink);
                    p.iconCentered("arrow-up", 14, ej, t.text);
                }
                if (ncards < part::MAX_PARTS) cards[ncards++] = { r.offset(0, 0), mi, i, ej };
                if (++col >= cols) { col = 0; rowY += 96 + 18; }
            }
            if (!any) { p.text(c.x + 48, y, "Разделов нет или диск не размечен", F.small, t.textFaint); rowY += 10; col = 1; }
            y = (col ? rowY + 96 + 18 : rowY) + 12;
        }
        p.restore(st);
    }

    int pcHit(int x, int y) {
        for (int i = 0; i < ncards; ++i) if (cards[i].r.contains(x, y)) return i;
        return -1;
    }

    int sideW() const { return 232; }
    // Панель сведений справа (F11), прячется сама, если окно узкое.
    bool infoOn = cfgInt("files.info", 0) != 0;
    int infoW() const { return infoOn && clientW() >= 860 ? FILE_INFO_W : 0; }
    Rect infoR() const { return Rect(clientW() - infoW(), 64, infoW(), clientH() - 64 - 34); }
    void toggleInfo() { infoOn = !infoOn; setCfgInt("files.info", infoOn ? 1 : 0); layout(); }
    int tabsH() const { return FILE_TAB_H; }
    Rect tabStrip() const { return Rect(sideW() + 2, 64, clientW() - sideW() - 2 - infoW(), FILE_TAB_H); }
    Rect fullContentR() const { return Rect(sideW() + 2, 64 + tabsH(), clientW() - sideW() - 2 - infoW(), clientH() - 64 - 34 - tabsH()); }
    // При двух панелях основная занимает левую половину, вторая правую.
    Rect contentR() const { Rect c = fullContentR(); if (split) c.w = c.w / 2 - 2; return c; }
    Rect splitR() const { Rect f = fullContentR(), c = contentR(); return Rect(c.right() + 4, f.y, f.right() - c.right() - 4, f.h); }

    // --- Вкладки: окно держит одну текущую папку, вкладки хранят снимки. ---
    void stash() {
        if (tabs.cur < 0) return;
        FileTab& t = tabs.tab[tabs.cur];
        t.dir = dir;
        t.nh = nh; t.hpos = hpos;
        for (int i = 0; i < nh && i < FileTab::HIST; ++i) t.hist[i] = hist[i];
    }
    void restore() {
        FileTab& t = tabs.tab[tabs.cur];
        nh = t.nh; hpos = t.hpos;
        for (int i = 0; i < nh; ++i) hist[i] = (fs::Node*)t.hist[i];
        fs::Node* d = (fs::Node*)t.dir;
        if (!d || fs::gone(d)) d = homeDir();
        go(d, false);
    }
    bool sessionItem(int i, char* out, int cap) override {
        if (i >= tabs.n) return false;
        fs::Node* d = i == tabs.cur ? dir : (fs::Node*)tabs.tab[i].dir;
        if (d && !fs::gone(d)) fs::pathOf(d, out, cap);
        return true;
    }
    int sessionCurrent() override { return tabs.cur; }
    void sessionOpen(const char* item) override { if (fs::Node* d = fs::lookup(item, nullptr)) newTab(d); }
    void sessionSelect(int i) override { switchTab(i); }
    void newTab(fs::Node* d) {
        if (!d || !d->isDir) return;
        stash();
        if (tabs.open(d) < 0) { messageBox(this, "Вкладки", "Больше двенадцати вкладок в одном окне не помещается.", "ОК", DLG_INFO, nullptr); return; }
        restore();
    }
    void switchTab(int i) {
        if (i < 0 || i >= tabs.n || i == tabs.cur) return;
        stash(); tabs.cur = i; restore();
    }
    void closeTab(int i) {
        if (tabs.n <= 1) { destroy(); return; }
        stash();
        if (nclosed == CLOSED_MAX) { for (int k = 1; k < CLOSED_MAX; ++k) closed[k - 1] = closed[k]; --nclosed; }
        closed[nclosed++] = tabs.tab[i];
        tabs.close(i); restore();
    }
    void reopenTab() {
        while (nclosed) {
            FileTab t = closed[--nclosed];
            if (!t.dir || fs::gone((fs::Node*)t.dir)) continue;
            stash();
            if (tabs.open(t.dir) < 0) { ++nclosed; return; }
            t.pinned = false;
            tabs.tab[tabs.cur] = t;
            restore();
            return;
        }
        notify("Вкладки", "Закрытых вкладок больше нет.", "app-files", N_INFO);
    }
    const char* folderIcon(const fs::Node* d) const {
        if (!d) return "folder";
        if (d == homeDir()) return "house";
        if (d == fs::root()) return "hard-drive";
        if (d == trashDir()) return "trash-2";
        for (int i = 0; i < safeCount(); ++i) if (safeRoot(i) == d) return "lock-keyhole";
        for (int k = 0; k < nplaces; ++k)
            if (placeNodes[k] == d) {
                if (k < nbase) return BASE[basePlace[k]].icon;
                const mount::Mounted* m = mount::at(placeMount[k]);
                return m && m->remote ? "network" : m && m->removable ? "usb" : "hard-drive";
            }
        return "folder";
    }
    void tabLabel(int i, char* out, int cap) {
        const FileTab& t = tabs.tab[i];
        const fs::Node* d = i == tabs.cur ? dir : (const fs::Node*)t.dir;
        scopy(out, t.name[0] ? t.name : !d ? "?" : d == fs::root() ? "Весь диск" : d->name, cap);
    }
    void tabMenu(int i, int x, int y) {
        const FileTab& t = tabs.tab[i];
        MenuItem mi[] = {
            { "Новая вкладка", "plus", "Ctrl+T", 1, false, false },
            { "Дублировать вкладку", "copy-plus", nullptr, 8, false, false },
            { "Вернуть закрытую вкладку", "undo-2", "Ctrl+Shift+T", 9, !nclosed, false },
            { "Отделить вкладку", "external-link", nullptr, 2, tabs.n <= 1, false },
            { "Переименовать вкладку", "pencil", nullptr, 3, false, false },
            { t.pinned ? "Открепить вкладку" : "Закрепить вкладку", t.pinned ? "pin-off" : "pin", nullptr, 10, false, false },
            { "Цветная метка", "palette", nullptr, 11, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Закрыть другие вкладки", "x", nullptr, 4, tabs.n <= 1, false },
            { "Закрыть вкладки слева", "chevron-left", nullptr, 5, i == 0, false },
            { "Закрыть вкладки справа", "chevron-right", nullptr, 6, i >= tabs.n - 1, false },
            { "Закрыть вкладку", "x", "Ctrl+W", 7, false, false },
        };
        Files* self = this;
        Point sp = toScreen(x, y);
        showMenu(this, sp.x, sp.y, mi, sizeof(mi) / sizeof(mi[0]), [self, i](int id) { self->tabAction(i, id); });
    }
    void tabAction(int i, int id) {
        if (i >= tabs.n) return;
        if (id == 1) { newTab(homeDir()); return; }
        if (id == 8) { switchTab(i); newTab(dir); return; }
        if (id == 9) { reopenTab(); return; }
        if (id == 10) { tabs.pin(i, !tabs.tab[i].pinned); invalidate(); return; }
        if (id == 11) { int& c = tabs.tab[i].tint; c = (c + 1) % TAB_TINTS; invalidate(); return; }
        if (id == 3) {
            Files* self = this;
            char cur[64]; tabLabel(i, cur, sizeof cur);
            inputBox(this, "Вкладка", "Имя вкладки (пустое - имя папки)", cur, [self, i](const char* v) {
                if (i < self->tabs.n) { scopy(self->tabs.tab[i].name, v, sizeof self->tabs.tab[i].name); self->invalidate(); }
            });
            return;
        }
        stash();
        if (id == 2) {
            FileTab out;
            if (tabs.detach(i, out)) { char p[256]; fs::pathOf((fs::Node*)out.dir, p, sizeof p); launchFiles(p); }
        } else if (id == 4) tabs.closeOthers(i);
        else if (id == 5) tabs.closeLeft(i);
        else if (id == 6) tabs.closeRight(i);
        else if (id == 7) { closeTab(i); return; }
        restore();
    }
    bool tabMouse(const MouseEvent& e) {
        TabEvent ev = bar.mouse(e, tabStrip(), tabs);
        if (ev.act == TAB_NONE) return false;
        invalidate(tabStrip());
        if (ev.act == TAB_SWITCH) switchTab(ev.tab);
        else if (ev.act == TAB_CLOSE) closeTab(ev.tab);
        else if (ev.act == TAB_NEW) newTab(homeDir());
        else if (ev.act == TAB_MENU) tabMenu(ev.tab, e.x, e.y);
        else if (ev.act == TAB_DETACH) tabAction(ev.tab, 2);
        if (bar.moving() && !dead) setTimer(TAB_TICK_MS);
        return true;
    }
    // Вкладку тащат: пока не отпустили, мышь целиком её, какие бы кнопки ни были под курсором.
    void onMouse(const MouseEvent& e) override {
        if ((bar.dragging() || band) && e.type != MOUSE_DOWN) { onMouseContent(e); return; }
        Form::onMouse(e);
        if (!dead && editPath && focusWidget() != path) endEdit();
    }

    // --- Путь: крошки или строка ввода ---
    void startEdit() {
        editPath = true;
        layout();
        setFocus(path);
        path->selectAll();
    }
    void endEdit() {
        if (!editPath) return;
        editPath = false;
        if (!pc) { char p[256]; fs::pathOf(dir, p, sizeof p); path->setText(p); }
        if (focusWidget() == path) setFocus(list);
        layout();
    }
    void crumbMenu(fs::Node* d, int x, int y) {
        MenuItem mi[] = {
            { "Открыть в новой вкладке", "square-plus", nullptr, 1, false, false },
            { "Открыть в новом окне", "external-link", nullptr, 2, false, false },
            { "Терминал здесь", "terminal", nullptr, 3, false, false },
            { "Копировать путь", "link", nullptr, 4, false, false },
        };
        Files* self = this;
        Point sp = toScreen(x, y);
        showMenu(this, sp.x, sp.y, mi, 4, [self, d](int id) {
            char p[256]; fs::pathOf(d, p, sizeof p);
            if (id == 1) self->newTab(d);
            else if (id == 2) launchFiles(p);
            else if (id == 3) terminalAt(p);
            else if (id == 4) copyPathOf(d);
        });
    }

    // --- Выделение нескольких файлов ---
    void press(int i, int button) {
        u32 m = keyboard::mods();
        pendingSingle = marks.press(i, button == BTN_LEFT, m & keyboard::M_CTRL, m & keyboard::M_SHIFT) ? i : -1;
        sideActive = false;
        invalidate();
    }
    void release() {
        if (pendingSingle < 0) return;
        marks.single(pendingSingle);
        pendingSingle = -1;
        invalidate();
    }
    int gather(fs::Node** out) const {
        int k = 0;
        for (int i = 0; i < n; ++i) if (marks.has(i)) out[k++] = items[i];
        return k;
    }
    void clipMarked(bool cut) {
        static fs::Node* set[FileMarks::MAX];
        int k = gather(set);
        if (k) clipFiles(set, k, cut);
        invalidate();
    }
    void renameMarked() {
        static fs::Node* set[FileMarks::MAX];
        int k = gather(set);
        for (int i = 0; i < k; ++i) {
            if (fs::readOnly(set[i])) { roMessage(); return; }
            if (!fs::canChange(set[i], fs::UID_USER)) { permMessage(); return; }
        }
        Files* self = this;
        if (k) renameMany(this, set, k, [self]() { self->marks.clear(); self->refresh(); });
    }
    void shareMarked() {
        static fs::Node* set[FileMarks::MAX];
        static char paths[16 * 1024];
        int k = gather(set), n = 0;
        for (int i = 0; i < k; ++i) {
            if (set[i]->isDir || n > (int)sizeof(paths) - 520) continue;
            fs::pathOf(set[i], paths + n, 512);
            n += (int)strlen(paths + n);
            paths[n++] = '\n';
        }
        paths[n] = 0;
        launch("share", paths);
    }
    // Поиск внутри файлов и карта места для открытой папки.
    void toolHere(const char* app) { char p[512]; fs::pathOf(dir, p, sizeof(p)); launch(app, p); }
    static void countText(char* out, int cap, int v) {
        char t[12]; int q = 0, k = 0;
        do { t[q++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (q && k < cap - 1) out[k++] = t[--q];
        out[k] = 0;
    }
    // Выделено несколько: один вопрос на всех, а не по окошку на файл.
    void removeMarked() {
        static fs::Node* set[FileMarks::MAX];
        int k = gather(set);
        if (k <= 1) { remove(k ? set[0] : nullptr); return; }
        bool forever = false;
        for (int i = 0; i < k; ++i) {
            if (fs::readOnly(set[i])) { roMessage(); return; }
            if (!fs::canChange(set[i], fs::UID_USER) || systemFile(set[i])) { permMessage(); return; }
            if (!trashReaches(set[i]) || fs::isAncestor(trashDir(), set[i])) forever = true;
        }
        char num[16]; countText(num, sizeof num, k);
        if (!forever) {
            int bad = 0;
            {
                UndoGroup g("Удаление");
                for (int i = 0; i < k; ++i) { thumbForget(set[i]); if (!moveToTrash(set[i])) ++bad; }
            }
            if (bad) notify("В Корзину ушло не всё", "Часть файлов диск не отдал, они на месте.", "shield-alert", N_WARN);
            char msg[64]; scopy(msg, ui::locale::english ? "Items: " : "Объектов: ", 64);
            int l = (int)strlen(msg); scopy(msg + l, num, 64 - l);
            if (bad < k) trashedNote(msg);
            marks.clear();
            refresh();
            return;
        }
        char msg[96]; scopy(msg, ui::locale::english ? "Items to delete: " : "Объектов: ", 96);
        int l = (int)strlen(msg); scopy(msg + l, num, 96 - l);
        l = (int)strlen(msg); scopy(msg + l, ui::locale::english ? ". They cannot be restored." : ". Вернуть их будет нельзя.", 96 - l);
        Files* self = this;
        fs::Node* where = dir;
        messageBox(this, "Удалить навсегда", msg, "Удалить|Отмена", DLG_WARN, [self, where](int r) {
            if (r != 0 || self->dir != where) return;
            int c = self->gather(set), bad = 0;
            for (int i = 0; i < c; ++i) { thumbForget(set[i]); if (!fs::remove(set[i])) ++bad; }
            if (bad) notify("Не удалилось", "Диск не дал удалить файл.", "shield-alert", N_WARN);
            self->marks.clear();
            self->refresh();
        });
    }
    void setGrid(bool on) {
        grid = on;
        setCfgInt("files.grid", on ? 1 : 0);
        bView->checked = on;
        layout();
        invalidate();
    }
    // Стрелки в сетке ходят по плиткам, а не по строкам спрятанного списка.
    bool gridKey(const KeyEvent& e) {
        using namespace keyboard;
        int d = e.key == K_LEFT ? -1 : e.key == K_RIGHT ? 1 : e.key == K_UP ? -tilesPerRow() : e.key == K_DOWN ? tilesPerRow() : 0;
        if (!d || !n || (e.mods & (M_ALT | M_CTRL))) return false;
        int to = list->selected < 0 ? 0 : list->selected + d;
        if (to < 0 || to >= n) return true;
        list->select(to);
        Rect c = gridR(), t = tileRect(to);
        if (t.y < c.y + 6) gridScroll = imax(0, gridScroll - (c.y + 6 - t.y));
        else if (t.bottom() > c.bottom() - 6) gridScroll += t.bottom() - c.bottom() + 6;
        invalidate();
        return true;
    }
    void bandMove(const MouseEvent& e) {
        if (e.type == MOUSE_UP) { band = false; invalidate(); return; }
        if (e.type != MOUSE_MOVE) return;
        if (!(e.buttons & BTN_LEFT)) { band = false; invalidate(); return; }
        Rect c = gridR();
        // У края содержимое само едет под рамкой.
        int rows = (n + tilesPerRow() - 1) / tilesPerRow(), most = imax(0, rows * tileH() + 20 - c.h);
        if (e.y > c.bottom()) gridScroll = imin(most, gridScroll + 16);
        else if (e.y < c.y) gridScroll = imax(0, gridScroll - 16);
        bandX1 = iclamp(e.x, c.x, c.right()); bandY1 = iclamp(e.y, c.y, c.bottom()) + gridScroll;
        Rect b = bandR();
        for (int i = 0; i < n; ++i) marks.on[i] = tileRect(i).intersects(b);
        invalidate(c);
    }
    Rect bandR() const {
        int x = imin(bandX0, bandX1), y = imin(bandY0, bandY1);
        return Rect(x, y - gridScroll, imax(bandX0, bandX1) - x, imax(bandY0, bandY1) - y);
    }
    static constexpr int TAB_TICK_MS = 16;

    void layout() override {
        int w = clientW();
        bBack->r = Rect(14, 12, 40, 40);
        bFwd->r = Rect(58, 12, 40, 40);
        bUp->r = Rect(102, 12, 40, 40);
        int right = w - 14;
        bView->r = Rect(right - 40, 12, 40, 40); right -= 52;
        bSplit->r = Rect(right - 40, 12, 40, 40); right -= 52;
        bSplit->checked = split;
        bNewFile->r = Rect(right - 104, 12, 104, 40); right -= 116;
        bNewDir->r = Rect(right - 112, 12, 112, 40); right -= 126;
        search->r = Rect(right - 220, 12, 220, 40); right -= 232;
        path->r = Rect(156, 12, right - 156, 40);
        crumbs->r = path->r;
        path->visible = editPath;
        crumbs->visible = !editPath;
        int listH = places->n * places->itemH + 8;
        showCard = 76 + listH <= clientH() - 34 - 104 - 8;
        places->r = Rect(10, 76, sideW() - 20, showCard ? clientH() - 76 - 146 : clientH() - 76 - 40);
        Rect c = contentR();
        bool inTrash = dir == trashDir() && !pc;
        bool ext = !pc && dir && (dir->flags & fs::NF_EXTERNAL);
        bool ro = pc || !dir || !fs::canCreateIn(dir, fs::UID_USER);
        bTrashEmpty->visible = inTrash;
        bNewDir->visible = bNewFile->visible = !ro;
        bEject->visible = false;
        if (ext) { const mount::Mounted* m = mount::at(mount::find(dir)); bEject->visible = m && m->removable; }
        bool safe = !pc && safeOf(dir) >= 0;
        if (safe) bEject->visible = true;
        const mount::Mounted* here = mount::at(mount::find(dir));
        bEject->setText(safe ? "Закрыть" : here && here->remote ? "Отключить" : "Извлечь");
        scopy(bEject->icon, safe ? "lock-keyhole" : here && here->remote ? "network" : "usb", sizeof(bEject->icon));
        int top = c.y + bannerH();
        // "Извлечь" живёт в плашке флешки справа: на панели она налезала на "Папку".
        bEject->r = Rect(c.right() - 12 - 4 - 126, c.y + 8 + 3, 126, 32);
        bTrashEmpty->r = Rect(c.right() - 214, c.y + 8, 200, 38);
        list->visible = !grid && !pc;
        list->r = Rect(c.x + 8, top + 6, c.w - 16, c.bottom() - top - 6);
        sList->visible = split;
        if (split) { Rect sr = splitR(); sList->r = Rect(sr.x + 8, sr.y + 6, sr.w - 16, sr.h - 6); }
        invalidate();
    }

    void go(fs::Node* d, bool record = true) {
        if (!d || !d->isDir) return;
        if (!fs::permits(d, fs::UID_USER, fs::M_R | fs::M_X)) {
            messageBox(this, "Нет доступа", "Эту папку может открыть только root.", "ОК", DLG_WARN, nullptr);
            return;
        }
        if (record) {
            if (hpos < nh - 1) nh = hpos + 1;
            if (nh == 64) { for (int i = 1; i < 64; ++i) hist[i - 1] = hist[i]; --nh; }
            hist[nh++] = d; hpos = nh - 1;
        }
        dir = d;
        pc = false;
        search->setText("");
        char p[256]; fs::pathOf(d, p, sizeof(p));
        path->setText(p);
        crumbs->set(d, folderIcon(d));
        marks.clear(); marks.anchor = -1;
        pendingSingle = -1; band = false;

        char t[96]; scopy(t, d == fs::root() ? "Весь диск" : d->name, 60);
        int l = (int)strlen(t); scopy(t + l, ui::locale::english ? " - Files" : " - Файлы", 96 - l);
        setTitle(t);
        places->selected = -1;
        for (int i = 0; i < nplaces; ++i) if (placeNodes[i] == d) places->selected = placeToNav(i);
        places->invalidate();
        fs::relist(d);                       // сетевую папку меняют и другие
        refresh();
        list->reset();
        gridScroll = 0;
        layout();
    }
    void back() { if (hpos > 0) { --hpos; go(hist[hpos], false); } }
    void forward() { if (hpos < nh - 1) { ++hpos; go(hist[hpos], false); } }

    bool lessThan(fs::Node* a, fs::Node* b) {
        if (a->isDir != b->isDir) return a->isDir;
        int c = 0;
        switch (sortCol) {
            case 1: c = a->mtime < b->mtime ? -1 : a->mtime > b->mtime; break;
            case 2: c = cmpName(fileType(a), fileType(b)); break;
            case 3: { u64 sa = fs::sizeOf(a), sb = fs::sizeOf(b); c = sa < sb ? -1 : sa > sb; break; }
            default: break;
        }
        if (!c) c = cmpName(a->name, b->name);
        return sortDesc ? c > 0 : c < 0;
    }

    void refresh() {
        static fs::Node* was[FileMarks::MAX];
        int nwas = gather(was);
        fs::Node* keep = (list->selected >= 0 && list->selected < n) ? items[list->selected] : nullptr;
        n = 0;

        bool ok = false;
        for (fs::Node* p = dir; p; p = p->parent) if (p == fs::root()) ok = true;
        if (!ok || fs::gone(dir)) { dir = homeDir(); char p[256]; fs::pathOf(dir, p, sizeof(p)); path->setText(p); crumbs->set(dir, folderIcon(dir)); nwas = 0; }
        fs::list(dir);
        const char* q = search->value();
        for (fs::Node* c = dir->firstChild; c && n < 1024; c = c->nextSibling) {
            bool hidden = (c->flags & fs::NF_HIDDEN) || c->name[0] == '.';
            if (hidden && dir != trashDir()) continue;
            if (q[0] && !containsCi(c->name, q)) continue;
            items[n++] = c;
        }
        for (int i = 1; i < n; ++i) { fs::Node* t = items[i]; int j = i - 1; while (j >= 0 && lessThan(t, items[j])) { items[j + 1] = items[j]; --j; } items[j + 1] = t; }
        list->selected = -1;
        for (int i = 0; i < n; ++i) if (items[i] == keep) list->selected = i;
        // Папка перечиталась или сменилась сортировка: выделенными остаются те же файлы.
        marks.clear(); marks.anchor = list->selected;
        for (int k = 0, from = 0; k < nwas; ++k)
            for (int i = 0; i < n; ++i) { int at = (from + i) % n; if (items[at] == was[k]) { marks.on[at] = true; from = at + 1; break; } }
        seenSeq = fs::changeSeq();
        bBack->enabled = hpos > 0; bFwd->enabled = hpos < nh - 1; bUp->enabled = dir->parent != nullptr;
        invalidate();
    }

    void onTimer() override {
        if (bar.tick(tabStrip(), tabs)) { invalidate(tabStrip()); setTimer(TAB_TICK_MS); return; }
        if (hoverTab >= 0 && bar.dropTab == hoverTab && wm::nowMs() - hoverT0 > 600) { switchTab(hoverTab); hoverTab = -1; }
        Form::onTimer();
        if (currentMountSig() != mountSig) { rebuildDevices(); if (pc) showPc(); else refresh(); layout(); }
        if (fs::changeSeq() != seenSeq) refresh();
        if (split && fs::changeSeq() != sSeen) sideRefresh();
        // Миниатюры доделываются понемногу: пока очередь не пуста, таймер чаще.
        if (thumbPump(THUMB_BUDGET_MS)) { invalidate(contentR()); if (infoW()) invalidate(infoR()); }
        setTimer(thumbPending() ? THUMB_TICK_MS : hoverTab >= 0 ? 100 : 500);
    }
    static constexpr int THUMB_BUDGET_MS = 12, THUMB_TICK_MS = 30, THUMB_SIDE = 104, THUMB_BOX_H = 68;

    // Файл под курсором, а если с него сняли выделение - первый из выделенных.
    fs::Node* selected() {
        int i = list->selected;
        if (i < 0 || i >= n || !marks.has(i)) i = marks.first(n);
        return i >= 0 ? items[i] : nullptr;
    }

    void open(int i) {
        if (i < 0 || i >= n) return;
        if (items[i]->isDir && !js::isAppPath(items[i]->name)) go(items[i]);
        else openFile(items[i]);
    }

    // Пустой файл и HTML для "Создать": как в Dolphin, только короткий список видов.
    void newBlank(bool html) {
        if (fs::readOnly(dir)) { roMessage(); return; }
        if (!fs::canCreateIn(dir, fs::UID_USER)) { permMessage(); return; }
        char nm[64];
        fs::uniqueName(dir, html ? "Новая страница" : "Новый файл", html ? ".html" : nullptr, nm, sizeof(nm));
        static const char PAGE[] = "<!doctype html>\n<html lang=\"ru\">\n<head>\n<meta charset=\"utf-8\">\n<title>Страница</title>\n</head>\n<body>\n\n</body>\n</html>\n";
        fs::Node* c = fs::createFile(dir, nm);
        undoCreated("Создание", c);
        if (c && html) fs::write(c, PAGE, sizeof(PAGE) - 1, false);
        refresh();
        for (int k = 0; k < n; ++k) if (items[k] == c) { list->select(k); rename(c); }
    }
    // "Ссылка": ярлык на адрес сайта или путь в системе, открывается двойным щелчком.
    void newLink() {
        if (fs::readOnly(dir)) { roMessage(); return; }
        if (!fs::canCreateIn(dir, fs::UID_USER)) { permMessage(); return; }
        Files* self = this;
        inputBox(this, "Новая ссылка", "Адрес сайта или путь к файлу:", "https://", [self](const char* v) {
            if (!v || !v[0] || !strcmp(v, "https://")) return;
            bool web = !strncmp(v, "http://", 7) || !strncmp(v, "https://", 8);
            char body[300]; scopy(body, web ? "url=" : "path=", sizeof(body));
            int l = (int)strlen(body); scopy(body + l, v, (int)sizeof(body) - l);
            l = (int)strlen(body); scopy(body + l, "\n", (int)sizeof(body) - l);
            char nm[64]; fs::uniqueName(self->dir, "Ссылка", ".ярлык", nm, sizeof(nm));
            fs::Node* c = fs::createFile(self->dir, nm);
            if (c) fs::write(c, body, (u64)strlen(body), false);
            undoCreated("Создание", c);
            self->refresh();
            for (int k = 0; k < self->n; ++k) if (self->items[k] == c) { self->list->select(k); self->rename(c); }
        }, "Создать");
    }
    void duplicate(fs::Node* f) {
        if (!f || !fs::canCreateIn(dir, fs::UID_USER)) { permMessage(); return; }
        Files* self = this;
        if (transfer(this, f, dir, false, [self]() { self->refresh(); })) refresh();
    }
    // Пробел: показать файл, не открывая программу. Стрелки в просмотре листают папку.
    void preview(fs::Node* f) {
        Files* self = this;
        quickLook(this, f, [self](int d) -> fs::Node* {
            int to = self->list->selected + d;
            if (to < 0 || to >= self->n) return nullptr;
            self->list->select(to);
            return self->items[to];
        });
    }
    void undoKey(bool again) {
        if (again) redoFiles(); else undoFiles();
        if (fs::gone(dir)) go(homeDir()); else refresh();
    }
    void copyPath(fs::Node* f) { copyPathOf(f ? f : dir); }

    void newItem(bool folder) {
        if (fs::readOnly(dir)) { roMessage(); return; }
        if (!fs::canCreateIn(dir, fs::UID_USER)) { permMessage(); return; }
        char nm[64];
        fs::uniqueName(dir, folder ? "Новая папка" : "Новый документ", folder ? nullptr : ".txt", nm, sizeof(nm));
        Files* self = this;
        inputBox(this, folder ? "Новая папка" : "Новый файл", folder ? "Название папки" : "Имя файла", nm, [self, folder](const char* name) {
            if (!fs::validName(name)) { messageBox(self, "Нельзя", "Имя не должно быть пустым или содержать \"/\".", "ОК", DLG_WARN, nullptr); return; }
            if (fs::find(self->dir, name)) { messageBox(self, "Уже есть", "Такое имя здесь уже есть.", "ОК", DLG_WARN, nullptr); return; }
            fs::Node* c = folder ? fs::mkdir(self->dir, name) : fs::createFile(self->dir, name);
            undoCreated("Создание", c);
            self->refresh();
            for (int k = 0; k < self->n; ++k) if (self->items[k] == c) self->list->select(k);
        }, "Создать");
    }

    void rename(fs::Node* f) {
        if (!f) return;
        if (fs::readOnly(f)) { roMessage(); return; }
        if (!fs::canChange(f, fs::UID_USER)) { permMessage(); return; }
        Files* self = this;
        inputBox(this, "Переименовать", "Новое имя", f->name, [self, f](const char* name) {
            renameAsk(self, f, name, [self](fs::Node*) { self->refresh(); });
            self->refresh();
        }, "Переименовать");
    }

    void permMessage() {
        messageBox(this, "Нет прав", "Здесь хозяин root. Поменять можно в Терминале через sudo.", "ОК", DLG_INFO, nullptr);
    }

    void roMessage() {
        messageBox(this, "Только чтение", "Этот раздел только для чтения: загрузочный EFI или диск с необычным размером сектора. Файлы можно открыть и скопировать.", "ОК", DLG_INFO, nullptr);
    }

    // На подключённом диске "временный" значит лишь то, что в образ дома файл не пишется.
    static bool systemFile(fs::Node* f) {
        return (f->flags & fs::NF_SYSTEM) || ((f->flags & fs::NF_VOLATILE) && !(f->flags & fs::NF_EXTERNAL));
    }
    void remove(fs::Node* f) {
        if (!f) return;
        thumbForget(f);
        if (fs::readOnly(f)) { roMessage(); return; }
        if (!fs::canChange(f, fs::UID_USER)) { permMessage(); return; }
        Files* self = this;
        bool inTrash = fs::isAncestor(trashDir(), f);
        if (!trashReaches(f)) {
            char msg[200]; scopy(msg, "Удалить \"", 200); int l = (int)strlen(msg); scopy(msg + l, f->name, 200 - l); l = (int)strlen(msg);
            scopy(msg + l, safeOf(f) >= 0 ? "\"? Из сейфа удаляется сразу, мимо корзины." : "\"? На флешке нет корзины, удалится сразу.", 200 - l);
            messageBox(this, "Удалить с диска", msg, "Удалить|Отмена", DLG_WARN, [self, f](int r) {
                if (r != 0) return;
                if (!fs::remove(f)) notify("Не удалилось", "Диск не дал удалить файл.", "shield-alert", N_WARN);
                self->refresh();
            });
            return;
        }
        if (systemFile(f)) {
            messageBox(this, "Системный файл", "Этот файл нужен системе. Всё равно удалить?", "Удалить|Отмена", DLG_WARN, [self, f](int r) {
                if (r == 0) { fs::remove(f); self->refresh(); }
            });
            return;
        }
        if (inTrash) {
            char msg[160]; scopy(msg, "Удалить \"", 160); int l = (int)strlen(msg); scopy(msg + l, f->name, 160 - l); l = (int)strlen(msg); scopy(msg + l, "\" навсегда?", 160 - l);
            messageBox(this, "Удалить навсегда", msg, "Удалить|Отмена", DLG_QUESTION, [self, f](int r) { if (r == 0) { fs::remove(f); self->refresh(); } });
            return;
        }
        char name[256];
        scopy(name, f->name, sizeof(name));           // в Корзине имя может стать другим
        if (moveToTrash(f)) trashedNote(name);
        else notify("Не удалилось", "Эту папку убрать нельзя, или диск не дал её перенести.", "shield-alert", N_WARN);
        refresh();
    }

    void emptyTrash() {
        Files* self = this;
        messageBox(this, "Очистить корзину", "Файлы удалятся навсегда.", "Очистить|Отмена", DLG_WARN, [self](int r) {
            if (r != 0) return;
            fs::Node* t = trashDir();
            while (t->firstChild) fs::remove(t->firstChild);
            audio::play(audio::SND_TRASH);
            self->refresh();
        });
    }

    void paste() { if (clipPaste(this, dir)) refresh(); }

    void buildPackage(fs::Node* n) {
        char out[256], err[96];
        if (!pkgBuild(n, out, sizeof(out), err, sizeof(err))) { notify("Пакет не собрался", err, "shield-alert", N_WARN); return; }
        notify("Пакет собран", "Файл .ypk лежит рядом, его можно отправить кому угодно.", "archive", N_OK);
        refresh();
    }

    void restoreFromTrash(fs::Node* f) {
        fs::Node* now = restoreTrashed(f);
        if (!now) { notify("Не восстановилось", "Диск не дал перенести файл.", "shield-alert", N_WARN); return; }
        char where[256];
        fs::pathOf(now->parent, where, sizeof(where));
        notify("Восстановлено", where, "rotate-ccw", N_OK);
        refresh();
    }

    void properties(fs::Node* f) { showProperties(this, f); }

    void context(int i, int x, int y) {
        fs::Node* f = (i >= 0 && i < n) ? items[i] : nullptr;
        Files* self = this;
        bool inTrash = dir == trashDir();
        bool ro = f ? !fs::canChange(f, fs::UID_USER) : !fs::canCreateIn(dir, fs::UID_USER);
        if (f) {
            char full[1024];
            fs::pathOf(f, full, sizeof(full));
            bool prior = versions::covers(full);
            MenuItem mi[] = {
                { "Открыть", "folder-open", "Enter", 1, false, false },
                { "Открыть в Редакторе", "notebook-pen", nullptr, 2, f->isDir, false },
                { f->isDir ? "Открыть в новой вкладке" : nullptr, "square-plus", nullptr, 15, false, false },
                { f->isDir ? "Открыть в новом окне" : nullptr, "external-link", nullptr, 16, false, false },
                { f->isDir ? "Терминал здесь" : nullptr, "terminal", nullptr, 19, false, false },
                { inTrash ? "Восстановить" : nullptr, "rotate-ccw", nullptr, 10, false, false },
                { nullptr, nullptr, nullptr, 0, false, false },
                { "Вырезать", "scissors", "Ctrl+X", 3, ro, false },
                { "Копировать", "copy", "Ctrl+C", 4, false, false },
                { "Копировать путь", "link", "Ctrl+Alt+C", 17, false, false },
                { "Дублировать", "copy-plus", "Ctrl+D", 18, !fs::canCreateIn(dir, fs::UID_USER), false },
                { !f->isDir && isArchiveName(f->name) ? "Распаковать" : nullptr, "archive", nullptr, 21, false, false },
                { isAudio(f) && !inTrash ? "Упаковать в ЫвакЛейер..." : nullptr, "layers", nullptr, 27, false, false },
                { f->isDir || inTrash ? nullptr : "На телефон", "smartphone", nullptr, 24, false, false },
                { f->isDir && !inTrash && safeOf(f) < 0 ? "Закрыть паролем..." : nullptr, "lock-keyhole", nullptr, 25, ro, false },
                { !f->isDir && !inTrash && prior ? "Прежние версии..." : nullptr, "history", nullptr, 26, false, false },
                { "Сжать в zip", "archive", nullptr, 20, !fs::canCreateIn(dir, fs::UID_USER), false },
                { "Вставить", "clipboard-paste", "Ctrl+V", 5, !clipNode() || !fs::canCreateIn(dir, fs::UID_USER), false },
                { nullptr, nullptr, nullptr, 0, false, false },
                { "Переименовать", "pencil", "F2", 6, ro, false },
                { inTrash ? "Удалить навсегда" : "В корзину", "trash-2", "Del", 7, ro, false },
                { nullptr, nullptr, nullptr, 0, false, false },
                { "Свойства", "info", nullptr, 8, false, false },
            };

            MenuItem out[32]; int k = 0;
            int many = marks.has(i) ? marks.count(n) : 1;
            if (many > 1) {
                MenuItem group[] = {
                    { "Вырезать", "scissors", "Ctrl+X", 3, ro, false },
                    { "Копировать", "copy", "Ctrl+C", 4, false, false },
                    { "Переименовать", "pencil", "F2", 6, ro, false },
                    { inTrash ? "Удалить навсегда" : "В корзину", "trash-2", "Del", 7, ro, false },
                    { "На телефон", "smartphone", nullptr, 24, inTrash, false },
                };
                showMenu(this, x, y, group, 5, [self](int id) {
                    if (id == 24) self->shareMarked();
                    else if (id == 6) self->renameMarked();
                    else if (id == 7) self->removeMarked(); else self->clipMarked(id == 3);
                });
                return;
            }
            bool app = f->isDir && js::isAppPath(f->name);
            bool share = app || hasExt(f->name, ".ytheme") || (!f->isDir && hasExt(f->name, ".js"));
            for (auto& m : mi) {
                if (!m.text && m.id) continue;
                if (m.id == 10 && !inTrash) continue;
                if ((m.id == 15 || m.id == 16 || m.id == 19) && !f->isDir) continue;
                if (m.id == 8 && share) out[k++] = { "Собрать пакет", "archive", nullptr, 14, false, false };
                if (m.id == 1 && app) {
                    out[k++] = { "Запустить", "play", "Enter", 1, false, false };
                    out[k++] = { "Открыть как папку", "folder-open", nullptr, 11, false, false };
                    out[k++] = { "Установить", "download", nullptr, 12, false, false };
                    out[k++] = { "Открыть в ЫвакIDE", "code-xml", nullptr, 13, false, false };
                    continue;
                }
                out[k++] = m;
            }
            showMenu(this, x, y, out, k, [self, i](int id) {
                if (i >= self->n) return;
                fs::Node* it = self->items[i];
                switch (id) {
                    case 1: self->open(i); break;
                    case 2: { char p[256]; fs::pathOf(it, p, sizeof(p)); launch("notepad", p); break; }
                    case 3: clipFiles(it, true); break;
                    case 4: clipFiles(it, false); break;
                    case 5: self->paste(); break;
                    case 6: self->rename(it); break;
                    case 7: self->remove(it); break;
                    case 8: self->properties(it); break;
                    case 10: self->restoreFromTrash(it); break;
                    case 11: self->go(it); break;
                    case 12: {
                        char p[256], nm[96]; fs::pathOf(it, p, sizeof(p));
                        if (js::installApp(p, nm, sizeof(nm))) notify("Приложение установлено", "Оно в Пуске, в \"Моих приложениях\".", "download", N_OK);
                        else notify("Не установилось", "Не получилось скопировать в ~/Приложения.", "shield-alert", N_WARN);
                        break;
                    }
                    case 13: { char p[256]; fs::pathOf(it, p, sizeof(p)); launch("ide", p); break; }
                    case 14: self->buildPackage(it); break;
                    case 15: self->newTab(it); break;
                    case 17: self->copyPath(it); break;
                    case 18: self->duplicate(it); break;
                    case 16: { char p[256]; fs::pathOf(it, p, sizeof(p)); launchFiles(p); break; }
                    case 19: { char p[256]; fs::pathOf(it, p, sizeof(p)); terminalAt(p); break; }
                    case 25: { char p[512]; fs::pathOf(it, p, sizeof(p)); launchSafe(p); break; }
                    case 26: { char p[1024]; fs::pathOf(it, p, sizeof(p)); versions::launchVersions(p); break; }
                    case 21: unpackHere(it); self->refresh(); break;
                    case 24: { char p[512]; fs::pathOf(it, p, sizeof(p)); launch("share", p); break; }
                    case 27: { char p[1024]; fs::pathOf(it, p, sizeof(p)); launch("ylayer", p); break; }
                    case 20: {
                        char nm[128], err[96];
                        if (compressToZip(it, nm, sizeof(nm), err, sizeof(err))) notify("Сжато", nm, "archive", N_OK);
                        else notify("Не сжалось", err, "shield-alert", N_WARN);
                        self->refresh();
                        break;
                    }
                }
            });
        } else {
            MenuItem mi[] = {
                { "Новая папка", "folder-plus", "Ctrl+N", 1, ro, false },
                { "Новый текстовый файл", "file-plus", nullptr, 2, ro, false },
                { "Пустой файл", "file", nullptr, 6, ro, false },
                { "HTML-файл", "file-code", nullptr, 7, ro, false },
                { "Сейф с паролем...", "lock-keyhole", nullptr, 17, ro || safeOf(dir) >= 0, false },
                { "Ссылка…", "link", nullptr, 10, ro, false },
                { "Вставить", "clipboard-paste", "Ctrl+V", 3, !clipNode() || ro, false },
                { nullptr, nullptr, nullptr, 0, false, false },
                { "Отменить", "undo-2", "Ctrl+Z", 13, !undoFilesName(), false },
                { "Повторить", nullptr, "Ctrl+Y", 14, !redoFilesName(), false },
                { nullptr, nullptr, nullptr, 0, false, false },
                { "Открыть терминал здесь", "terminal", nullptr, 4, false, false },
                { "Искать внутри файлов", "search", "Ctrl+Shift+F", 15, false, false },
                { "Что занимает место", "hard-drive", nullptr, 16, false, false },
                { "Обновить", "refresh-cw", "F5", 5, false, false },
                { nullptr, nullptr, nullptr, 0, false, false },
                { "Новая вкладка", "square-plus", "Ctrl+T", 8, false, false },
                { "Копировать путь к папке", "link", nullptr, 9, false, false },
                { "Выделить всё", nullptr, "Ctrl+A", 12, !n, false },
                { "Панель сведений", "info", "F11", 11, false, infoOn },
            };
            showMenu(this, x, y, mi, sizeof(mi) / sizeof(mi[0]), [self](int id) {
                if (id == 1) self->newItem(true);
                else if (id == 2) self->newItem(false);
                else if (id == 3) self->paste();
                else if (id == 4) { char p[256]; fs::pathOf(self->dir, p, sizeof(p)); terminalAt(p); }
                else if (id == 5) { fs::relist(self->dir); self->refresh(); }
                else if (id == 15) self->toolHere("find");
                else if (id == 16) self->toolHere("diskmap");
                else if (id == 17) { char p[512]; scopy(p, "новый:", sizeof(p)); int l = (int)strlen(p); fs::pathOf(self->dir, p + l, sizeof(p) - (u64)l); launchSafe(p); }
                else if (id == 6) self->newBlank(false);
                else if (id == 7) self->newBlank(true);
                else if (id == 8) self->newTab(self->dir);
                else if (id == 9) self->copyPath(nullptr);
                else if (id == 10) self->newLink();
                else if (id == 11) self->toggleInfo();
                else if (id == 13 || id == 14) self->undoKey(id == 14);
                else if (id == 12) { self->marks.all(self->n); self->invalidate(); }
            });
        }
    }

    bool listKey(const KeyEvent& e) {
        if (!e.down) return false;
        using namespace keyboard;
        bool ctrl = e.mods & M_CTRL, alt = e.mods & M_ALT;
        fs::Node* f = selected();
        if (grid && !pc && gridKey(e)) return true;
        if (ctrl && !alt && e.key == 'a') { marks.all(n); invalidate(); return true; }
        if (e.key == K_ESC && marks.count(n) > 1) { marks.single(list->selected); invalidate(); return true; }
        if (e.key == K_BACKSPACE || (alt && e.key == K_UP)) { if (dir->parent) go(dir->parent); return true; }
        if (e.key == K_F11) { toggleInfo(); return true; }
        if (alt && e.key == K_LEFT) { back(); return true; }
        if (alt && e.key == K_RIGHT) { forward(); return true; }
        if (e.key == K_F2 && f) { if (marks.count(n) > 1) renameMarked(); else rename(f); return true; }
        if (e.key == K_DELETE && f) { removeMarked(); return true; }
        if (split && e.key == K_TAB) { sideActive = true; setFocus(sList); invalidate(); return true; }
        if (split && (e.key == K_F5 || e.key == K_F6)) { if (f) transferAcross(f, sDir, e.key == K_F6); return true; }
        if (e.key == K_F3) { toggleSplit(); return true; }
        if (e.key == K_F5) { fs::relist(dir); refresh(); return true; }
        if (ctrl && !alt && e.key == 'c' && f) { clipMarked(false); return true; }
        if (ctrl && e.key == 'x' && f) { clipMarked(true); return true; }
        if (ctrl && e.key == 'v') { paste(); return true; }
        if (ctrl && e.key == 'n') { newItem(true); return true; }
        if (ctrl && (e.key == 'z' || e.key == 'y')) { undoKey(e.key == 'y' || (e.mods & M_SHIFT)); return true; }
        if (ctrl && e.key == 'd' && f) { duplicate(f); return true; }
        if (ctrl && alt && e.key == 'c') { copyPath(f); return true; }
        if (alt && e.key == keyboard::K_ENTER && f) { properties(f); return true; }
        if (ctrl && e.key == 'l') { startEdit(); return true; }
        if (ctrl && (e.mods & M_SHIFT) && e.key == 'f') { toolHere("find"); return true; }
        if (ctrl && e.key == 'f') { setFocus(search); return true; }

        if (!ctrl && !alt && e.key == K_SPACE && f) { preview(f); return true; }
        if (!ctrl && !alt && e.cp > ' ') {
            for (int k = 1; k <= n; ++k) {
                int i = (list->selected + k) % n;
                u32 c0; utf8Decode(items[i]->name, -1, c0);
                if (lowerCp(c0) == lowerCp(e.cp)) { list->select(i); return true; }
            }
        }
        return false;
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (e.down && (e.mods & keyboard::M_ALT) && e.key == keyboard::K_LEFT) { back(); return true; }
        if (e.down && (e.mods & keyboard::M_CTRL)) {
            using namespace keyboard;
            if (e.key == 't') { if (e.mods & M_SHIFT) reopenTab(); else newTab(homeDir()); return true; }
            if (e.key == K_PGUP || e.key == K_PGDN) {
                int d = e.key == K_PGUP ? -1 : 1;
                stash();
                if (e.mods & M_SHIFT) tabs.move(tabs.cur, tabs.cur + d);
                else { tabs.next(d); restore(); }
                invalidate();
                return true;
            }
            if (e.key == 'w') { closeTab(tabs.cur); return true; }
            if (e.key == keyboard::K_TAB) { stash(); tabs.next(e.mods & keyboard::M_SHIFT ? -1 : 1); restore(); return true; }
        }
        if (e.down && (e.mods & keyboard::M_ALT) && e.key >= '1' && e.key <= '9') { switchTab(e.key == '9' ? tabs.n - 1 : e.key - '1'); return true; }
        return listKey(e);
    }
    // Клавиши вкладок работают и тогда, когда курсор стоит в списке или строке поиска.
    bool onKey(const KeyEvent& e) override {
        using namespace keyboard;
        bool ctrl = e.mods & M_CTRL, alt = e.mods & M_ALT;
        bool tabKey = (ctrl && (e.key == 't' || e.key == 'w' || e.key == K_TAB || e.key == K_PGUP || e.key == K_PGDN)) ||
                      (alt && !ctrl && e.key >= '1' && e.key <= '9');
        bool done = e.down && tabKey ? onKeyContent(e) : Form::onKey(e);
        if (!dead && editPath && focusWidget() != path) endEdit();
        return done;
    }

    void paintHeader(Painter& p, Rect r) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        static const char* COLS[] = { "Имя", "Изменён", "Тип", "Размер" };
        int xs[5]; colX(r, xs);
        for (int c = 0; c < 4; ++c) {
            if (xs[c + 1] - xs[c] < 20) continue;   // спрятанная колонка
            Rect cr(xs[c], r.y, xs[c + 1] - xs[c], r.h);
            int al = c == 3 ? AL_RIGHT : AL_LEFT;
            Rect tr = c == 3 ? Rect(cr.x, cr.y, cr.w - 26, cr.h) : cr;
            p.textIn(tr, COLS[c], F.bold, sortCol == c ? t.text : t.textDim, al | AL_VCENTER);
            if (sortCol == c) {
                int tw = textWidth(F.bold, COLS[c]);
                int ax = c == 3 ? tr.right() - tw - 20 : tr.x + tw + 6;
                p.icon(sortDesc ? "chevron-down" : "chevron-up", 14, ax, r.y + (r.h - 14) / 2, t.accent);
            }
        }
        p.fill(Rect(r.x, r.bottom() - 2, r.w, 2), t.ink);
    }

    void colX(Rect r, int* xs) {
        int w = r.w;
        xs[0] = r.x + 44;
        xs[4] = r.right() - 14;
        xs[3] = xs[4] - 110;
        // Узкий список (окно с панелью сведений): колонку "Тип" убираю, имени важнее.
        xs[2] = xs[3] - (w > 760 ? 180 : w >= 640 ? 120 : 0);
        xs[1] = xs[2] - (w >= 640 ? 150 : 130);
    }

    void headerClick(int x) {
        int xs[5]; colX(Rect(0, 0, list->r.w, 0), xs);
        int c = 0;
        for (int i = 1; i < 4; ++i) if (x >= xs[i]) c = i;
        if (c == sortCol) sortDesc = !sortDesc; else { sortCol = c; sortDesc = false; }
        refresh();
    }

    void iconBadge(Painter& p, fs::Node* f, int x, int y, int sz) { p.icon(fileArt(f), sz, x, y); }

    // --- Вторая панель ---
    void toggleSplit() {
        split = !split;
        if (split) { if (!sDir) sDir = dir; sideRefresh(); }
        else { sideActive = false; setFocus(list); }
        layout(); invalidate();
    }

    void sideGo(fs::Node* d) {
        if (!d || !d->isDir || !fs::permits(d, fs::UID_USER, fs::M_R | fs::M_X)) return;
        sDir = d;
        sideRefresh();
        sList->select(0);
    }

    void sideRefresh() {
        if (!sDir || fs::gone(sDir)) sDir = homeDir();
        fs::list(sDir);
        sn = 0;
        sUp = sDir->parent != nullptr;
        if (sUp) sItems[sn++] = sDir->parent;
        int first = sn;
        for (fs::Node* c = sDir->firstChild; c && sn < 1024; c = c->nextSibling) {
            if (((c->flags & fs::NF_HIDDEN) || c->name[0] == '.') && sDir != trashDir()) continue;
            sItems[sn++] = c;
        }
        for (int i = first + 1; i < sn; ++i) { fs::Node* t = sItems[i]; int j = i - 1; while (j >= first && lessThan(t, sItems[j])) { sItems[j + 1] = sItems[j]; --j; } sItems[j + 1] = t; }
        if (sList->selected >= sn) sList->selected = -1;
        sSeen = fs::changeSeq();
        invalidate();
    }

    fs::Node* sideSelected() {
        int i = sList->selected;
        if (i < 0 || i >= sn || (sUp && i == 0)) return nullptr;
        return sItems[i];
    }

    void sideOpen(int i) {
        if (i < 0 || i >= sn) return;
        if (sItems[i]->isDir) sideGo(sItems[i]);
        else openFile(sItems[i]);
    }

    bool sideKey(const KeyEvent& e) {
        if (!e.down) return false;
        using namespace keyboard;
        fs::Node* f = sideSelected();
        if (e.key == K_TAB) { sideActive = false; setFocus(list); invalidate(); return true; }
        if (e.key == K_BACKSPACE) { if (sDir->parent) sideGo(sDir->parent); return true; }
        if (e.key == K_F3) { toggleSplit(); return true; }
        if ((e.key == K_F5 || e.key == K_F6) && f) { transferAcross(f, dir, e.key == K_F6); return true; }
        if (e.key == K_DELETE && f) { remove(f); return true; }
        if (e.key == K_F2 && f) { rename(f); return true; }
        return false;
    }

    // Копия или перенос в папку другой панели. Имя занято - берётся "имя (2)".
    void transferAcross(fs::Node* f, fs::Node* dest, bool moveIt) {
        if (!f || !dest || f->parent == dest || f == dest) return;
        if (f->isDir && fs::isAncestor(f, dest)) { messageBox(this, "Не получилось", "Папку нельзя положить внутрь неё самой.", "ОК", DLG_WARN, nullptr); return; }
        if (!fs::canCreateIn(dest, fs::UID_USER)) { messageBox(this, "Нет доступа", "В эту папку нельзя писать.", "ОК", DLG_WARN, nullptr); return; }
        Files* self = this;
        transfer(this, f, dest, moveIt, [self]() { self->refresh(); self->sideRefresh(); });
        refresh(); sideRefresh();
    }

    void sideStartDrag(int i) {
        if (i < 0 || i >= sn || (sUp && i == 0)) return;
        static DragData d;
        d = DragData();
        d.count = 1;
        fs::pathOf(sItems[i], d.paths[0], sizeof(d.paths[0]));
        scopy(d.label, sItems[i]->name, sizeof(d.label));
        scopy(d.icon, fileArt(sItems[i]), sizeof(d.icon));
        d.source = this;
        wm::beginDrag(d);
    }

    void sidePaintHeader(Painter& p, Rect r) {
        const Theme& t = theme();
        char path[256]; fs::pathOf(sDir, path, sizeof(path));
        p.iconCentered("folder", 18, Rect(r.x + 6, r.y, 24, r.h), t.textDim);
        p.textIn(Rect(r.x + 36, r.y, r.w - 44, r.h), path, fonts().bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    void sidePaintRow(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        fs::Node* f = sItems[i];
        Rect rr = r.inset(2, 2);
        if (sel) { p.fillRound(rr, RADIUS_S, mix(t.window, t.accent, 60)); p.strokeRound(rr, RADIUS_S, 2, t.ink); }
        else if (hov) p.fillRound(rr, RADIUS_S, t.hover);
        bool up = sUp && i == 0;
        if (up) p.iconCentered("arrow-up", 20, Rect(r.x + 10, r.y, 24, r.h), t.textDim);
        else iconBadge(p, f, r.x + 6, r.y + (r.h - 32) / 2, 32);
        p.textIn(Rect(r.x + 46, r.y, r.w - 160, r.h), up ? ".." : f->name, sel ? F.bold : F.bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (up) return;
        char b[40];
        if (f->isDir) scopy(b, "папка", 12); else sizeText(fs::sizeOf(f), b);
        p.textIn(Rect(r.right() - 110, r.y, 100, r.h), b, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
    }

    void startDrag(int i) {
        if (i < 0 || i >= n || pc) return;
        static DragData d;
        d = DragData();
        pendingSingle = -1;
        int many = marks.has(i) ? marks.count(n) : 1;
        if (many > DragData::MAX) {
            notify("Файлы", "Мышью переносится до 32 файлов за раз. Для большего подойдут Ctrl+C и Ctrl+V.", "app-files", N_INFO);
            return;
        }
        if (many <= 1) fs::pathOf(items[i], d.paths[d.count++], sizeof(d.paths[0]));
        else for (int k = 0; k < n; ++k) if (marks.has(k)) fs::pathOf(items[k], d.paths[d.count++], sizeof(d.paths[0]));
        if (many > 1) {
            scopy(d.label, ui::locale::english ? "Items: " : "Объектов: ", sizeof(d.label));
            int l = (int)strlen(d.label); countText(d.label + l, (int)sizeof(d.label) - l, many);
        } else scopy(d.label, items[i]->name, sizeof(d.label));
        scopy(d.icon, fileArt(items[i]), sizeof(d.icon));
        d.source = this;
        wm::beginDrag(d);
    }

    fs::Node* dropDest(int x, int y, int& row, int& place, bool& here) {
        row = -1; place = -1; here = false;
        int tb = bar.tabAt(tabStrip(), tabs, x, y);
        if (tb >= 0) { fs::Node* d = tb == tabs.cur ? dir : (fs::Node*)tabs.tab[tb].dir; return d && !fs::gone(d) ? d : nullptr; }
        if (fs::Node* d = crumbs->folderAt(x, y)) return d;
        if (places->r.contains(x, y)) {
            int idx = (y - places->r.y + places->scroll) / places->itemH;

            for (int k = 0; k < nplaces; ++k) if (placeToNav(k) == idx) { place = idx; return placeNodes[k]; }
            return nullptr;
        }
        if (split && splitR().contains(x, y)) {
            int i = sList->rowAt(y);
            if (i >= 0 && i < sn && sItems[i]->isDir && !(sUp && i == 0)) return sItems[i];
            return sDir;
        }
        if (pc || !contentR().contains(x, y) || !dir) return nullptr;
        int i = grid ? gridAt(x, y) : list->rowAt(y);
        if (i >= 0 && i < n && items[i]->isDir) { row = i; return items[i]; }
        here = true;
        return dir;
    }

    int effectFor(const DragData& d, fs::Node* dest) {
        if (!dest || !dest->isDir || !fs::canCreateIn(dest, fs::UID_USER)) return DROP_NONE;
        bool copy = keyboard::mods() & keyboard::M_CTRL;
        int ok = 0;
        for (int k = 0; k < d.count; ++k) {
            fs::Node* f = fs::lookup(d.paths[k], nullptr);
            if (!f || f == dest || f->parent == dest) continue;
            if (f->isDir && fs::isAncestor(f, dest)) continue;
            if (!fs::canChange(f, fs::UID_USER) || mount::find(f) != mount::find(dest)) copy = true;
            ++ok;
        }
        return ok ? (copy ? DROP_COPY : DROP_MOVE) : DROP_NONE;
    }

    int onDragOver(int x, int y, const DragData& d) override {
        int row, place; bool here;
        fs::Node* dest = dropDest(x, y, row, place, here);
        int eff = effectFor(d, dest);
        if (eff == DROP_NONE) { row = -1; place = -1; here = false; }
        // Файл подержали над вкладкой - она открывается, и его можно донести до папки внутри.
        int tb = bar.tabAt(tabStrip(), tabs, x, y);
        if (tb != bar.dropTab) {
            bar.dropTab = tb;
            hoverTab = tb == tabs.cur ? -1 : tb;
            hoverT0 = wm::nowMs();
            if (hoverTab >= 0) setTimer(100);
            invalidate(tabStrip());
        }
        fs::Node* cd = eff == DROP_NONE ? nullptr : crumbs->folderAt(x, y);
        if (cd != crumbs->drop) { crumbs->drop = cd; crumbs->invalidate(); }
        if (row != dropRow || place != dropPlace || here != dropHere) { dropRow = row; dropPlace = place; dropHere = here; invalidate(); }
        return eff;
    }
    int hoverTab = -1;
    u64 hoverT0 = 0;
    void onDragLeave() override {
        hoverTab = bar.dropTab = -1;
        crumbs->drop = nullptr;
        invalidate(tabStrip()); crumbs->invalidate();
        if (dropRow >= 0 || dropPlace >= 0 || dropHere) { dropRow = dropPlace = -1; dropHere = false; invalidate(); }
    }

    void onDrop(int x, int y, const DragData& d, int effect) override {
        int row, place; bool here;
        fs::Node* dest = dropDest(x, y, row, place, here);
        onDragLeave();
        if (effectFor(d, dest) == DROP_NONE) return;
        Files* self = this;
        UndoGroup undo(effect != DROP_COPY ? "Перенос" : "Копирование");
        for (int k = 0; k < d.count; ++k) {
            fs::Node* f = fs::lookup(d.paths[k], nullptr);
            if (!f || f == dest || f->parent == dest || (f->isDir && fs::isAncestor(f, dest))) continue;
            transfer(this, f, dest, effect != DROP_COPY, [self]() { self->refresh(); });
        }
        refresh();
    }

    void paint(Painter& p) override {
        Form::paint(p);
        if (dropPlace >= 0) {
            const Theme& t = theme();
            Rect r(places->r.x, places->r.y + dropPlace * places->itemH - places->scroll, places->r.w, places->itemH);
            p.strokeRound(r.inset(1, 1), RADIUS_S, 3, t.accent);
        }
        if (dropHere) {
            const Theme& t = theme();
            p.strokeRound(contentR().inset(4, 4), RADIUS, 3, t.accent);
        }
        if (split) {
            const Theme& t = theme();
            p.strokeRound((sideActive ? splitR() : contentR()).inset(2, 2), RADIUS, 2, t.accent);
        }
    }

    void paintRow(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        fs::Node* f = items[i];
        Rect rr = r.inset(2, 2);
        bool cursor = sel;
        sel = marks.has(i);
        if (i == dropRow) {
            p.fillRound(rr, RADIUS_S, mix(t.window, t.accent, 90));
            p.strokeRound(rr, RADIUS_S, 3, t.accent);
        } else if (sel) {
            p.fillRound(rr, RADIUS_S, mix(t.window, t.accent, 60));
            p.strokeRound(rr, RADIUS_S, 2, t.ink);
        } else if (hov) p.fillRound(rr, RADIUS_S, t.hover);
        else if (cursor) p.strokeRound(rr, RADIUS_S, 1, withAlpha(t.ink, 90));
        bool cut = clipIsCut() && clipHas(f);
        if (cut) p.setAlpha(120);
        iconBadge(p, f, r.x + 6, r.y + (r.h - 32) / 2, 32);
        int xs[5]; colX(r, xs);
        p.textIn(Rect(xs[0], r.y, xs[1] - xs[0] - 12, r.h), f->name, sel ? F.bold : F.bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        char b[40];
        dateText(f->mtime, b);
        p.textIn(Rect(xs[1], r.y, xs[2] - xs[1] - 8, r.h), b, F.small, t.textDim, AL_LEFT | AL_VCENTER);
        if (xs[3] - xs[2] > 20) p.textIn(Rect(xs[2], r.y, xs[3] - xs[2] - 8, r.h), fileType(f), F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (f->isDir && (f->flags & fs::NF_EXTERNAL)) { scopy(b, "папка", 12); }
        else if (f->isDir) { int c = fs::childCount(f); char* o = b; int v = c; char tt[12]; int q = 0; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) *o++ = tt[--q]; scopy(o, ui::locale::english ? (c == 1 ? " item" : " items") : " шт.", 12); }
        else sizeText(fs::sizeOf(f), b);
        p.textIn(Rect(xs[3], r.y, xs[4] - xs[3], r.h), b, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
        p.setAlpha(255);
    }

    int tileW() const { return 132; }
    int tileH() const { return 128; }
    int tilesPerRow() const { return imax(1, (contentR().w - 16) / tileW()); }
    // Плашка корзины или устройства над содержимым: сетка начинается под ней, иначе
    // первая строка значков уезжала под жёлтую полосу.
    int bannerH() const {
        if (pc || !dir) return 0;
        return dir == trashDir() || (dir->flags & fs::NF_EXTERNAL) || safeOf(dir) >= 0 ? 52 : 0;
    }
    Rect gridR() const { Rect c = contentR(); int h = bannerH(); return Rect(c.x, c.y + h, c.w, c.h - h); }

    Rect tileRect(int i) const {
        Rect c = gridR();
        int cols = tilesPerRow();
        return Rect(c.x + 8 + (i % cols) * tileW(), c.y + 10 + (i / cols) * tileH() - gridScroll, tileW() - 8, tileH() - 8);
    }

    void paintGrid(Painter& p) {
        const Theme& t = theme();
        Rect c = gridR();
        Painter::State st = p.save();
        p.clipRect(c);
        for (int i = 0; i < n; ++i) {
            Rect r = tileRect(i);
            if (r.bottom() < c.y || r.y > c.bottom()) continue;
            bool sel = marks.has(i), hov = i == gridHover;
            if (sel) { p.fillRound(r.offset(3, 3), RADIUS_S, t.hardShadow); p.fillRound(r, RADIUS_S, mix(t.window, t.accent, 60)); p.strokeRound(r, RADIUS_S, 2, t.ink); }
            else if (hov) { p.fillRound(r, RADIUS_S, t.hover); p.strokeRound(r, RADIUS_S, 2, withAlpha(t.ink, 70)); }
            if (i == dropRow) { p.fillRound(r, RADIUS_S, mix(t.window, t.accent, 90)); p.strokeRound(r, RADIUS_S, 3, t.accent); }
            const Surface* th = grid ? fileThumb(items[i], THUMB_SIDE, p.surface().scale) : nullptr;
            if (th) {
                int tw = th->w / th->scale, thh = th->h / th->scale;
                if (thh > THUMB_BOX_H) { tw = imax(1, tw * THUMB_BOX_H / thh); thh = THUMB_BOX_H; }
                Rect tr(r.x + (r.w - tw) / 2, r.y + 6 + (THUMB_BOX_H - thh) / 2, tw, thh);
                if (tw == th->w / th->scale) p.blit(*th, tr.x, tr.y);
                else p.blitScaled(*th, tr, true);
                p.strokeRound(tr, 2, 1, withAlpha(t.ink, 90));
                // Видео отличаем от картинки кружком с треугольником посередине кадра.
                if (isVideoFile(items[i])) {
                    float cx = tr.x + tr.w / 2.0f, cy = tr.y + tr.h / 2.0f;
                    p.fillCircle(cx, cy, 13, rgba(0x000000, 150));
                    float xy[6] = { cx - 4, cy - 7, cx - 4, cy + 7, cx + 7, cy };
                    p.polygon(xy, 3, rgb(0xFFFFFF));
                }
            } else iconBadge(p, items[i], r.x + (r.w - 64) / 2, r.y + 8, 64);
            p.textIn(Rect(r.x + 6, r.y + 78, r.w - 12, 36), items[i]->name, fonts().small, t.text, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
        }
        if (band) {
            Rect b = bandR();
            p.fillRound(b, 4, withAlpha(t.accent, 45));
            p.strokeRound(b, 4, 1, t.accent);
        }
        if (!n) p.textIn(c, "Папка пуста", fonts().body, t.textFaint, AL_CENTER | AL_VCENTER);
        p.restore(st);
    }

    int gridAt(int x, int y) {
        for (int i = 0; i < n; ++i) if (tileRect(i).contains(x, y)) return i;
        return -1;
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();

        p.fill(Rect(0, 62, clientW(), 2), t.ink);
        p.fill(Rect(0, 64, sideW(), clientH() - 64), t.sidebar);
        p.fill(Rect(sideW(), 64, 2, clientH() - 64), t.ink);

        const fs::Stats& st = diskStats();
        Rect card(14, clientH() - 34 - 104, sideW() - 28, 92);
        if (showCard) {
        p.fillRound(card.offset(4, 4), RADIUS_S, t.hardShadow);
        p.fillRound(card, RADIUS_S, t.card);
        p.strokeRound(card, RADIUS_S, 2, t.ink);
        p.icon("hard-drive", 16, card.x + 12, card.y + 12, t.text);
        bool onDisk = mount::homeOnDisk();
        p.text(card.x + 36, card.y + 9, onDisk ? mount::homeLabel() : fs::mounted() ? "Раздел YVAK" : "Только в памяти", F.bold, t.text);
        if (onDisk || fs::mounted()) {
            u64 total = onDisk ? mount::homeTotalBytes() : st.persistCap;
            u64 used = onDisk ? mount::homeTotalBytes() - mount::homeFreeBytes() : st.persistBytes;
            u64 cap = total ? total : 1;
            int pct = (int)(used * 100 / cap);
            Rect bar(card.x + 12, card.y + 42, card.w - 24, 12);
            p.fillRound(bar, 6, t.window);
            p.fillRound(Rect(bar.x, bar.y, imax(12, bar.w * pct / 100), 12), 6, pct > 85 ? t.danger : t.accent);
            p.strokeRound(bar, 6, 2, t.ink);
            char a[24], b[24], line[64];
            sizeText(used, a); sizeText(total, b);
            scopy(line, a, 64); int l = (int)strlen(line); scopy(line + l, " из ", 64 - l); l = (int)strlen(line); scopy(line + l, b, 64 - l);
            p.text(card.x + 12, card.y + 62, line, F.caption, t.textDim);
        } else p.textWrap(Rect(card.x + 12, card.y + 38, card.w - 24, 50), "Диска нет, после выключения файлы пропадут", F.caption, t.textDim);
        }
        if (dir == trashDir() && !pc) {
            Rect c = contentR();
            p.text(c.x + 18, c.y + 16, "Корзина", F.body, t.textDim);
        }
        if (!pc && safeOf(dir) >= 0) {
            Rect c = contentR();
            Rect b(c.x + 12, c.y + 8, c.w - 24, 38);
            p.fillRound(b, RADIUS_S, mix(t.window, rgb(0x2FB88A), 90));
            p.strokeRound(b, RADIUS_S, 2, t.ink);
            p.icon("lock-keyhole", 16, b.x + 12, b.y + 11, t.text);
            p.textIn(Rect(b.x + 36, b.y, bEject->r.x - 8 - (b.x + 36), b.h), "Сейф открыт: файлы только в памяти, на диск идёт шифр", F.bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }
        if (!pc && (dir->flags & fs::NF_EXTERNAL)) {
            Rect c = contentR();
            const mount::Mounted* m = mount::at(mount::find(dir));
            Rect b(c.x + 12, c.y + 8, c.w - 24, 38);
            p.fillRound(b, RADIUS_S, mix(t.window, rgb(0xF2B229), 90));
            p.strokeRound(b, RADIUS_S, 2, t.ink);
            p.icon(m && m->remote ? "network" : m && m->removable ? "usb" : "hard-drive", 16, b.x + 12, b.y + 11, t.text);
            char line[200]; int k = 0;
            auto addl = [&](const char* x) { for (; *x && k < 190; ++x) line[k++] = *x; };
            if (m) {
                addl(m->name); addl("  ·  "); addl(vol::fsName(m->v->type)); if (!m->v->writable()) addl("  ·  только чтение");
                char a[24], bb[24]; sizeText(m->v->freeBytes(), a); sizeText(m->v->totalBytes(), bb);
                addl("  ·  свободно "); addl(a); addl(" из "); addl(bb);
            } else if (mount::onHome(dir)) {
                addl(mount::homeLabel()); addl("  ·  "); addl(vol::fsName(mount::homeFsType()));
                char a[24], bb[24]; sizeText(mount::homeFreeBytes(), a); sizeText(mount::homeTotalBytes(), bb);
                addl("  ·  свободно "); addl(a); addl(" из "); addl(bb);
            } else addl(locale::part(backups::showing(dir) ? "Резервная копия, только чтение. Нужные файлы можно скопировать отсюда." : "Устройство отключено"));
            line[k] = 0;
            int textW = (bEject->visible ? bEject->r.x - 8 : b.right() - 12) - (b.x + 36);
            p.textIn(Rect(b.x + 36, b.y, textW, b.h), line, F.bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }
        bar.paint(p, tabStrip(), tabs);
        if (pc) paintPc(p);
        else if (grid) paintGrid(p);
        if (infoW() && !pc) paintFileInfo(p, infoR(), selected() ? selected() : dir);

        int sy = clientH() - 34;
        p.fill(Rect(0, sy, clientW(), 2), t.ink);
        p.fill(Rect(0, sy + 2, clientW(), 32), t.sidebar);
        char s[200]; int k = 0;
        auto add = [&](const char* x) { x = ui::locale::part(x); for (; *x && k < 190; ++x) s[k++] = *x; };
        char num[16]; int v = n, q = 0; char tt[12]; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); int o = 0; while (q) num[o++] = tt[--q]; num[o] = 0;
        add(ui::locale::english ? "Items: " : "Объектов: "); add(num);
        fs::Node* f = selected();
        int many = marks.count(n);
        if (many > 1) {
            u64 sum = 0; bool dirs = false;
            for (int i = 0; i < n; ++i) if (marks.has(i)) { if (items[i]->isDir) dirs = true; else sum += fs::sizeOf(items[i]); }
            char b[24];
            add(ui::locale::english ? "   |   Selected: " : "   |   Выбрано: "); countText(b, sizeof b, many); add(b);
            if (sum) { sizeText(sum, b); add(", "); add(b); }
            if (sum && dirs) add(ui::locale::english ? " without folders" : " без папок");
        } else if (f) { add(ui::locale::english ? "   |   Selected: " : "   |   Выбрано: "); add(f->name); if (!f->isDir) { char b[24]; sizeText(fs::sizeOf(f), b); add(", "); add(b); } }
        if (fs::Node* c = clipNode()) { add(ui::locale::english ? "   |   Clipboard: " : "   |   В буфере: "); add(c->name); if (clipCount() > 1) { char b[24]; countText(b, sizeof b, clipCount() - 1); add(" + "); add(b); } add(ui::locale::english ? (clipIsCut() ? " (cut)" : " (copied)") : (clipIsCut() ? " (вырезано)" : " (скопировано)")); }
        s[k] = 0;
        p.textIn(Rect(16, sy + 2, clientW() - 220, 32), s, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        const char* sv = !fs::mounted() ? "без диска" : fs::unsaved() ? "сохраняется…" : "всё сохранено";
        p.textIn(Rect(clientW() - 200, sy + 2, 184, 32), sv, F.small, fs::unsaved() ? t.warning : t.success, AL_RIGHT | AL_VCENTER);
    }

    void onMouseContent(const MouseEvent& e) override {
        if (band) { bandMove(e); return; }
        if (tabMouse(e)) return;
        if (pc) {
            Rect c = contentR();
            if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) {
                int h = e.type == MOUSE_LEAVE ? -1 : pcHit(e.x, e.y);
                if (h != pcHover) { pcHover = h; invalidate(); }
            } else if (e.type == MOUSE_WHEEL && c.contains(e.x, e.y)) {
                pcScroll = imax(0, pcScroll - e.wheel * 60); invalidate();
            } else if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
                int h = pcHit(e.x, e.y);
                if (h < 0) return;
                const mount::Mounted* m = mount::at(cards[h].mount);
                if (m && m->removable && cards[h].eject.contains(e.x, e.y)) { ejectMount(cards[h].mount); return; }
                if (m) go(m->root);
                else if (parts[cards[h].part].yvak) go(fs::root());
            }
            return;
        }
        if (!grid) return;
        Rect c = gridR();
        if (e.type == MOUSE_MOVE && gDragIdx >= 0 && (e.buttons & BTN_LEFT)) {
            int dx = e.x - gDragX, dy = e.y - gDragY;
            if (dx * dx + dy * dy > 36) { int i = gDragIdx; gDragIdx = -1; startDrag(i); return; }
        }
        if (e.type == MOUSE_UP) { if (gDragIdx >= 0) release(); gDragIdx = -1; return; }
        if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) {
            int h = e.type == MOUSE_LEAVE ? -1 : gridAt(e.x, e.y);
            if (h != gridHover) { gridHover = h; invalidate(); }
        } else if (e.type == MOUSE_WHEEL && c.contains(e.x, e.y)) {
            int rows = (n + tilesPerRow() - 1) / tilesPerRow();
            gridScroll = iclamp(gridScroll - e.wheel * 60, 0, imax(0, rows * tileH() + 20 - c.h));
            invalidate();
        } else if (e.type == MOUSE_DOWN && c.contains(e.x, e.y)) {
            int i = gridAt(e.x, e.y);
            if (e.button == BTN_LEFT || e.button == BTN_RIGHT) press(i, e.button);
            list->selected = i;
            if (e.button == BTN_LEFT && i < 0) {
                band = true;
                bandX0 = bandX1 = e.x; bandY0 = bandY1 = e.y + gridScroll;
            }
            if (e.button == BTN_LEFT && i >= 0) { gDragIdx = i; gDragX = e.x; gDragY = e.y; }
            setFocus(list);
            invalidate();
            if (e.button == BTN_LEFT && e.clicks == 2 && i >= 0) { pendingSingle = -1; open(i); return; }
            if (e.button == BTN_RIGHT) { Point sp = toScreen(e.x, e.y); context(i, sp.x, sp.y); }
        }
    }
};
}

Window* launchFiles(const char* arg) {
    Files* f = new Files(arg);
    f->setIcon("app-files");
    f->centerOn(nullptr);
    // Второе окно со сдвигом, иначе оно ложится точно поверх первого и его не видно.
    int same = 0;
    for (int i = 0; i < wm::count(); ++i) if (!wm::at(i)->dead && !strcmp(wm::at(i)->icon, "app-files")) ++same;
    if (same) f->moveTo(f->frame.x + (same % 5) * 34, f->frame.y + (same % 5) * 30);
    wm::add(f, true);
    return f;
}
}
