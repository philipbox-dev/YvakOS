// ЫвакОС - общее для работы с файлами + диалог "Открыть/Сохранить".
#include "fileutil.hpp"
#include "applist.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/rtc.hpp"
#include "../apps/shell.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/string.h"
#include "../media/player.hpp"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
}

bool hasExt(const char* name, const char* ext) {
    int n = (int)strlen(name), m = (int)strlen(ext);
    if (m > n) return false;
    for (int i = 0; i < m; ++i) {
        char a = name[n - m + i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (a != ext[i]) return false;
    }
    return true;
}

bool isImage(fs::Node* n) {
    if (!n || n->isDir) return false;
    if (hasExt(n->name, ".qoi") || hasExt(n->name, ".ykt") || hasExt(n->name, ".png") || hasExt(n->name, ".PNG") ||
        hasExt(n->name, ".jpg") || hasExt(n->name, ".JPG") || hasExt(n->name, ".jpeg") || hasExt(n->name, ".bmp")) return true;
    return n->data && n->size >= 4 && ((n->data[0] == 'q' && n->data[1] == 'o' && n->data[2] == 'i' && n->data[3] == 'f') ||
                                       (n->data[0] == 'Y' && n->data[1] == 'K' && n->data[2] == 'T'));
}

const char* fileIcon(fs::Node* n) {
    if (n->isDir) return "folder";
    if (hasExt(n->name, ".ярлык")) return "link";
    if (isImage(n)) return "file-image";
    if (hasExt(n->name, ".ykd")) return "file-text";
    if (hasExt(n->name, ".pdf")) return "book-open";
    if (hasExt(n->name, ".ys") || hasExt(n->name, ".c") || hasExt(n->name, ".h")) return "file-code";
    if (isVideo(n)) return "app-audias";
    if (isAudio(n)) return "file-audio";
    if (hasExt(n->name, ".bin")) return "app-window";
    if (hasExt(n->name, ".txt") || hasExt(n->name, ".md") || hasExt(n->name, ".conf")) return "file-text";
    return "file";
}

namespace {
const char* folderArt(fs::Node* n) {
    static const struct { const char* name; const char* art; } HOME[] = {
        { "Документы", "art-folder-docs" }, { "Загрузки", "art-folder-down" }, { "Картинки", "art-folder-pics" },
        { "Музыка", "art-folder-music" }, { "Видео", "art-folder-video" }, { "Desktop", "art-folder-desk" }, { "Приложения", "art-folder-apps" },
    };
    for (const auto& h : HOME) if (!strcmp(n->name, h.name) && n->parent == homeDir()) return h.art;
    return n == homeDir() ? "art-folder-home" : "art-folder";
}
}

const char* fileArt(fs::Node* n) {
    if (n->isDir) return folderArt(n);
    static const struct { const char* ext; const char* art; } BY_EXT[] = {
        { ".ярлык", "art-link" }, { ".pdf", "art-pdf" }, { ".ykd", "art-doc" }, { ".doc", "art-doc" }, { ".docx", "art-doc" },
        { ".odt", "art-doc" }, { ".rtf", "art-doc" }, { ".xls", "art-table" }, { ".xlsx", "art-table" }, { ".ods", "art-table" },
        { ".csv", "art-table" }, { ".md", "art-md" }, { ".txt", "art-text" }, { ".log", "art-log" },
        { ".conf", "art-conf" }, { ".cfg", "art-conf" }, { ".ini", "art-conf" }, { ".yml", "art-conf" }, { ".yaml", "art-conf" },
        { ".toml", "art-conf" }, { ".html", "art-web" }, { ".htm", "art-web" }, { ".url", "art-web" },
        { ".ys", "art-code" }, { ".c", "art-c" }, { ".h", "art-h" }, { ".cpp", "art-cpp" }, { ".hpp", "art-h" },
        { ".py", "art-py" }, { ".js", "art-js" }, { ".ts", "art-code" }, { ".css", "art-css" }, { ".json", "art-json" },
        { ".xml", "art-xml" }, { ".sh", "art-sh" }, { ".rs", "art-rust" }, { ".go", "art-code" }, { ".java", "art-java" },
        { ".docm", "art-doc" }, { ".dot", "art-doc" }, { ".dotx", "art-doc" }, { ".ott", "art-doc" }, { ".fodt", "art-doc" },
        { ".epub", "art-book" }, { ".fb2", "art-book" }, { ".fb2.zip", "art-book" }, { ".ppt", "art-slides" }, { ".pptx", "art-slides" },
        { ".pps", "art-slides" }, { ".ppsx", "art-slides" }, { ".odp", "art-slides" }, { ".fodp", "art-slides" }, { ".xlsm", "art-table" },
        { ".xlt", "art-table" }, { ".tsv", "art-table" }, { ".fods", "art-table" }, { ".tgz", "art-archive" },
        { ".zip", "art-archive" }, { ".tar", "art-archive" }, { ".gz", "art-archive" }, { ".xz", "art-archive" },
        { ".zst", "art-archive" }, { ".7z", "art-archive" }, { ".rar", "art-archive" }, { ".ypk", "art-archive" },
        { ".deb", "art-deb" }, { ".iso", "art-disk" }, { ".img", "art-disk" }, { ".bin", "art-program" },
        { ".elf", "art-program" }, { ".exe", "art-program" }, { ".appimage", "art-program" }, { ".ttf", "art-font" },
        { ".otf", "art-font" }, { ".gif", "art-image" }, { ".webp", "art-image" }, { ".svg", "art-image" },
    };
    if (isImage(n)) return "art-image";
    if (isVideo(n)) return "art-video";
    if (isAudio(n)) return "art-audio";
    for (const auto& e : BY_EXT) if (hasExt(n->name, e.ext)) return e.art;
    return "art-file";
}

const char* trashArt() {
    fs::Node* t = trashDir();
    return t && t->firstChild ? "art-trash-full" : "art-trash";
}

Color fileTint(fs::Node* n) {
    if (n->isDir) return rgb(0xF2B229);
    if (hasExt(n->name, ".ярлык")) return rgb(0x8A94A6);
    if (isImage(n)) return rgb(0xA07CF0);
    if (hasExt(n->name, ".ys") || hasExt(n->name, ".c") || hasExt(n->name, ".h")) return rgb(0x3DBE7E);
    if (isVideo(n)) return rgb(0xE8503A);
    if (isAudio(n)) return rgb(0xF57FB0);
    if (hasExt(n->name, ".bin")) return rgb(0x4F86F0);
    if (hasExt(n->name, ".pdf")) return rgb(0xE8503A);
    if (hasExt(n->name, ".ykd")) return rgb(0x2FB8C6);
    // Белая плитка на бумажном фоне не видна, текстовым файлам даём свой цвет.
    if (isTextFile(n) || hasExt(n->name, ".txt") || hasExt(n->name, ".md") || hasExt(n->name, ".conf"))
        return rgb(0x9AA7B8);
    return rgb(0xD8D2C2);
}

const char* fileType(fs::Node* n) {
    if (n->isDir) return "Папка";
    if (hasExt(n->name, ".ярлык")) return "Ярлык";
    if (isImage(n)) return "Картинка";
    if (hasExt(n->name, ".ykd")) return "Документ";
    if (hasExt(n->name, ".pdf")) return "Документ PDF";
    if (hasExt(n->name, ".ys")) return "Программа на Ыскрипте";
    if (hasExt(n->name, ".c")) return "Исходник на Си";
    if (hasExt(n->name, ".txt")) return "Текст";
    if (hasExt(n->name, ".md")) return "Markdown";
    if (hasExt(n->name, ".conf")) return "Настройки";
    if (isVideo(n)) return "Видео";
    if (isAudio(n)) return "Звук";
    if (hasExt(n->name, ".bin")) return "Программа";
    if (hasExt(n->name, ".epub") || hasExt(n->name, ".fb2") || hasExt(n->name, ".fb2.zip")) return "Книга";
    if (hasExt(n->name, ".ppt") || hasExt(n->name, ".pptx") || hasExt(n->name, ".pps") || hasExt(n->name, ".ppsx") || hasExt(n->name, ".odp")) return "Презентация";
    static const struct { const char* art; const char* type; } BY_ART[] = {
        { "art-doc", "Документ" }, { "art-table", "Таблица" }, { "art-text", "Текст" }, { "art-conf", "Настройки" },
        { "art-web", "Веб-страница" }, { "art-code", "Исходный код" }, { "art-archive", "Архив" },
        { "art-log", "Текст" }, { "art-deb", "Архив" }, { "art-book", "Книга" }, { "art-slides", "Презентация" },
        { "art-c", "Исходный код" }, { "art-cpp", "Исходный код" }, { "art-h", "Исходный код" }, { "art-py", "Исходный код" },
        { "art-js", "Исходный код" }, { "art-json", "Исходный код" }, { "art-css", "Исходный код" }, { "art-xml", "Исходный код" },
        { "art-java", "Исходный код" }, { "art-rust", "Исходный код" }, { "art-sh", "Исходный код" },
        { "art-disk", "Образ диска" }, { "art-program", "Программа" }, { "art-font", "Шрифт" }, { "art-image", "Картинка" },
    };
    const char* art = fileArt(n);
    for (const auto& a : BY_ART) if (!strcmp(art, a.art)) return a.type;
    return "Файл";
}

bool isVideo(fs::Node* n) { return n && !n->isDir && media::isVideoName(n->name); }

bool isAudio(fs::Node* n) { return n && !n->isDir && !isVideo(n) && media::isAudioName(n->name); }

bool isTextFile(fs::Node* n) {
    if (n->isDir || isImage(n) || isVideo(n) || isAudio(n)) return false;
    if (hasExt(n->name, ".ykw") || hasExt(n->name, ".bin") || hasExt(n->name, ".ykm") || hasExt(n->name, ".ykd") ||
        hasExt(n->name, ".pdf")) return false;

    u64 lim = n->size < 512 ? n->size : 512;
    for (u64 i = 0; i < lim; ++i) if (n->data[i] == 0) return false;
    return true;
}

void sizeText(u64 n, char* out) {
    int k = 0;
    auto num = [&](u64 v) { char t[24]; int q = 0; do { t[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) out[k++] = t[--q]; };
    auto str = [&](const char* s) { for (; *s; ++s) out[k++] = *s; };
    if (n >= 1024ull * 1024 * 1024) { num(n / (1024ull * 1024 * 1024)); out[k++] = ','; num(n * 10 / (1024ull * 1024 * 1024) % 10); str(" ГБ"); }
    else if (n >= 1024ull * 1024) { num(n / (1024ull * 1024)); out[k++] = ','; num(n * 10 / (1024ull * 1024) % 10); str(" МБ"); }
    else if (n >= 1024) { num(n / 1024); str(" КБ"); }
    else { num(n); str(" байт"); }
    out[k] = 0;
}

void dateText(u32 stamp, char* out, bool withTime) {
    rtc::DateTime d = rtc::localFromEpoch(stamp);
    int k = 0;
    auto two = [&](int v) { out[k++] = (char)('0' + v / 10 % 10); out[k++] = (char)('0' + v % 10); };
    two(d.day); out[k++] = '.'; two(d.month); out[k++] = '.';
    int y = d.year; out[k++] = (char)('0' + y / 1000 % 10); out[k++] = (char)('0' + y / 100 % 10); two(y % 100);
    if (withTime) { out[k++] = ' '; two(d.hour); out[k++] = ':'; two(d.minute); }
    out[k] = 0;
}

fs::Node* homeDir() {
    fs::Node* h = fs::resolve(shell::userHome(), nullptr);
    if (!h || !h->isDir) h = fs::mkdirs(shell::userHome());
    return h ? h : fs::root();
}

fs::Node* userDir(const char* name) {
    fs::Node* h = homeDir();
    fs::Node* d = fs::find(h, name);
    if (!d) d = fs::mkdir(h, name);
    return d && d->isDir ? d : h;
}

fs::Node* trashDir() {
    fs::Node* h = homeDir();
    fs::Node* t = fs::find(h, ".корзина");
    if (!t) { t = fs::mkdir(h, ".корзина"); if (t) t->flags |= fs::NF_HIDDEN; }
    return t;
}

fs::Node* appDataDir(const char* app) {
    fs::Node* h = homeDir();
    fs::Node* base = fs::find(h, ".ывак");
    if (!base) { base = fs::mkdir(h, ".ывак"); if (base) base->flags |= fs::NF_HIDDEN; }
    if (!base) return h;
    fs::Node* d = fs::find(base, app);
    if (!d) d = fs::mkdir(base, app);
    return d ? d : base;
}

char* readAll(fs::Node* f, int* lenOut) {
    if (!f || f->isDir) return nullptr;
    if (!f->data && f->ext) fs::load(f);
    char* b = (char*)allocBytes(f->size + 1);
    if (!b) return nullptr;
    if (f->size) memcpy(b, f->data, f->size);
    b[f->size] = 0;
    if (lenOut) *lenOut = (int)f->size;
    return b;
}

bool writeAll(fs::Node* dir, const char* name, const char* data, int len) {
    fs::Node* f = fs::createFile(dir, name);
    return f && fs::write(f, data, (u64)len, false);
}

bool moveToTrash(fs::Node* n) {
    fs::Node* t = trashDir();
    if (!t || fs::isAncestor(t, n) || n == homeDir() || n == fs::root()) return fs::remove(n);

    char nm[64];
    fs::uniqueName(t, n->name, nullptr, nm, sizeof(nm));
    if (!fs::move(n, t)) return false;
    fs::rename(n, nm);
    return true;
}

namespace {
class FileDlg : public Form {
public:
    int mode;
    fs::Node* dir;
    fs::Node* items[512];
    int n = 0;
    ListView* list;
    TextField* path;
    TextField* name;
    Button* ok;
    NavList* places;
    fs::Node* placeNodes[8];
    Fn<void(const char*)> pick;

    FileDlg(int m, const char* title, const char* start, const char* defName) : Form(title, 760, 500, WF_DIALOG | WF_RESIZE) {
        mode = m;
        minW = 600; minH = 380;
        places = add(new NavList());
        int k = 0;
        auto place = [&](const char* label, const char* icon, fs::Node* nd) { if (nd && k < 8) { places->add(label, icon); placeNodes[k++] = nd; } };
        place("Домашняя", "house", homeDir());
        place("Документы", "file-text", userDir("Документы"));
        place("Загрузки", "download", userDir("Загрузки"));
        place("Картинки", "image", userDir("Картинки"));
        fs::Node* media = fs::resolve("/media", nullptr);
        if (media && media->isDir) place("Носители", "usb", media);
        place("Корень", "hard-drive", fs::root());
        places->selected = -1;
        FileDlg* self = this;
        places->onSelect = [self](int i) { self->go(self->placeNodes[i]); };
        path = add(new TextField(""));
        path->onEnter = [self]() { self->typedPath(); };
        list = add(new ListView());
        list->rowH = 34;
        list->count = [self]() { return self->n; };
        list->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->row(p, i, r, sel, hov); };
        list->onActivate = [self](int i) { self->activate(i); };
        // Первая строка ".." хранится как nullptr: щелчок по ней ронял систему.
        list->onSelect = [self](int i) {
            if (i < 0 || i >= self->n || !self->items[i] || self->items[i]->isDir || !self->name) return;
            self->name->setText(self->items[i]->name);
        };
        name = nullptr;
        if (mode == FD_SAVE) { name = add(new TextField("Имя файла")); name->setText(defName); name->onEnter = [self]() { self->accept(); }; }
        ok = add(new Button(mode == FD_SAVE ? "Сохранить" : mode == FD_FOLDER ? "Выбрать папку" : "Открыть", BTN_PRIMARY));
        ok->onClick = [self]() { self->accept(); };
        Button* cancel = add(new Button("Отмена", BTN_SECONDARY));
        cancel->onClick = [self]() { self->destroy(); };
        cancel->tag = 99;
        fs::Node* sd = start ? resolveUser(start) : nullptr;
        if (sd && !sd->isDir) sd = sd->parent;
        go(sd ? sd : userDir("Документы"));
        layout();
        setFocus(name ? (Widget*)name : (Widget*)list);
        if (name) name->selectStem();
    }

    void layout() override {
        int w = clientW(), h = clientH();
        places->r = Rect(12, 16, 180, h - 32);
        path->r = Rect(208, 16, w - 224, 40);
        int bottom = h - 16 - 42;
        list->r = Rect(208, 68, w - 224, bottom - 16 - 68 - (name ? 56 : 0));
        if (name) name->r = Rect(208, bottom - 16 - 44, w - 224, 44);
        ok->r = Rect(w - 16 - 150, bottom, 150, 42);
        for (int i = 0; i < nw_; ++i) if (widgets_[i]->tag == 99) widgets_[i]->r = Rect(w - 16 - 150 - 12 - 120, bottom, 120, 42);
    }

    void go(fs::Node* d) {
        if (!d || !d->isDir) return;
        dir = d;
        n = 0;
        if (d->parent) items[n++] = nullptr;
        fs::list(d);
        for (int pass = 0; pass < 2; ++pass)
            for (fs::Node* c = d->firstChild; c && n < 512; c = c->nextSibling) {
                if (c->flags & fs::NF_HIDDEN || c->name[0] == '.') continue;
                if ((pass == 0) != c->isDir) continue;
                if (mode == FD_FOLDER && !c->isDir) continue;
                items[n++] = c;
            }
        char p[256]; fs::pathOf(d, p, sizeof(p));
        path->setText(p);
        list->reset();
        invalidate();
    }

    void row(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        if (sel) { p.fillRound(r.inset(2, 1), RADIUS_S, t.highlight); p.strokeRound(r.inset(2, 1), RADIUS_S, 2, t.ink); }
        else if (hov) p.fillRound(r.inset(2, 1), RADIUS_S, t.hover);
        fs::Node* it = items[i];
        if (!it) { p.icon("arrow-up", 16, r.x + 14, r.y + 9, t.textDim); p.text(r.x + 42, r.y + 7, "..", fonts().body, t.textDim); return; }
        p.icon(fileArt(it), 24, r.x + 10, r.y + (r.h - 24) / 2);
        p.textIn(Rect(r.x + 42, r.y, r.w - 200, r.h), it->name, fonts().body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        char b[32];
        if (it->isDir) b[0] = 0; else sizeText(it->size, b);
        p.textIn(Rect(r.right() - 150, r.y, 136, r.h), b, fonts().small, t.textDim, AL_RIGHT | AL_VCENTER);
    }

    void activate(int i) {
        fs::Node* it = items[i];
        if (!it) { go(dir->parent); return; }
        if (it->isDir) { go(it); return; }
        if (mode == FD_OPEN) { choose(it); return; }
        if (name) name->setText(it->name);
        accept();
    }

    void choose(fs::Node* f) {
        char p[256]; fs::pathOf(f, p, sizeof(p));
        Fn<void(const char*)> cb = pick;
        destroy();
        if (cb) cb(p);
    }

    // "~" в начале пути значит домашнюю папку, как в терминале.
    static fs::Node* resolveUser(const char* p) {
        if (!p || !p[0]) return nullptr;
        if (p[0] != '~') return fs::resolve(p, nullptr);
        char full[300]; scopy(full, shell::userHome(), sizeof(full));
        int l = (int)strlen(full); scopy(full + l, p + 1, (int)sizeof(full) - l);
        return fs::resolve(full, nullptr);
    }

    // В строку пути вписали путь руками: папку открываем, файл сразу выбираем.
    bool typedPath() {
        fs::Node* n = resolveUser(path->value());
        if (!n) return false;
        if (n->isDir) { if (n != dir) { go(n); return true; } return false; }
        if (mode == FD_OPEN) { choose(n); return true; }
        if (mode == FD_SAVE && name) { go(n->parent); name->setText(n->name); return true; }
        return false;
    }

    void accept() {
        if (typedPath()) return;
        if (mode == FD_FOLDER) { choose(list->selected > 0 && items[list->selected] ? items[list->selected] : dir); return; }
        if (mode == FD_OPEN) {
            int s = list->selected;
            if (s >= 0 && items[s] && !items[s]->isDir) choose(items[s]);
            else if (s >= 0) activate(s);
            return;
        }
        if (!name || !name->length()) return;
        if (!fs::validName(name->value())) { messageBox(this, "Имя файла", "Имя не должно быть пустым или содержать \"/\".", "ОК", DLG_WARN, nullptr); return; }
        char p[256]; fs::pathOf(dir, p, sizeof(p));
        int l = (int)strlen(p);
        if (l > 1) p[l++] = '/';
        scopy(p + l, name->value(), 256 - l);
        fs::Node* ex = fs::find(dir, name->value());
        FileDlg* self = this;
        if (ex && ex->isDir) { go(ex); return; }
        if (ex) {
            char full[256]; scopy(full, p, 256);
            messageBox(this, "Заменить файл?", "Такой файл уже есть. Заменить?", "Заменить|Отмена", DLG_QUESTION, [self](int r) {
                if (r != 0) return;
                char pp[256]; fs::pathOf(self->dir, pp, sizeof(pp));
                int ll = (int)strlen(pp); if (ll > 1) pp[ll++] = '/';
                scopy(pp + ll, self->name->value(), 256 - ll);
                Fn<void(const char*)> cb = self->pick;
                self->destroy();
                if (cb) cb(pp);
            });
            return;
        }
        Fn<void(const char*)> cb = pick;
        destroy();
        if (cb) cb(p);
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        p.fill(Rect(0, 0, 204, clientH()), t.sidebar);
        p.fill(Rect(204, 0, 2, clientH()), t.ink);
    }
    bool onKeyContent(const KeyEvent& e) override {
        if (e.down && e.key == keyboard::K_BACKSPACE && focusWidget() == list && dir->parent) { go(dir->parent); return true; }
        return false;
    }
    void onAccept() override { accept(); }
    void onEscape() override { destroy(); }
};
}

void fileDialog(Window* owner, int mode, const char* title, const char* startDir, const char* defaultName, Fn<void(const char*)> onPick) {
    FileDlg* d = new FileDlg(mode, title, startDir, defaultName);
    d->pick = onPick;
    d->owner = owner;
    d->centerOn(owner);
    wm::add(d, true);
}

const fs::Stats& diskStats() {
    constexpr u64 REFRESH_MS = 2000;
    static fs::Stats cached{};
    static u64 at = 0;
    static bool have = false;
    u64 now = wm::nowMs();
    if (!have || now - at >= REFRESH_MS) {
        fs::Stats s;
        if (fs::tryStats(&s)) { cached = s; have = true; at = now; }
    }
    return cached;
}
}
