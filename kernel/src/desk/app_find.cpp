// ЫвакОС - Поиск в файлах: по именам и по тому, что внутри. Читает тексты любого вида,
// Word, Excel, OpenDocument, RTF, EPUB и PDF.
#include "../doc/office.hpp"
#include "../doc/pdf.hpp"
#include "../drivers/keyboard.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include "../ui/locale.hpp"
#include "../ui/widgets.hpp"
#include "applist.hpp"
#include "bgjob.hpp"
#include "fileclip.hpp"
#include "filescan.hpp"
#include "fileutil.hpp"
#include "textfind.hpp"

namespace yvak::desk {
namespace {
constexpr int MAX_HITS = 2000;
constexpr u64 PIECE = 256 * 1024, OVERLAP = 1024;
constexpr u64 DOC_MAX = 32ull << 20;
constexpr int SNIP = 220, LEAD = 60;
enum Where { W_BOTH, W_NAMES, W_INSIDE };

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

struct Hit {
    u32 node;
    char line[SNIP];                     // пусто - совпало имя
    int mark, markLen;
};

struct FindJob : BgJob {
    char root[512], what[256];
    int where = W_BOTH;
    FileScan scan;
    Hit* hits = nullptr;
    volatile int n = 0;
    char* buf = nullptr;

    ~FindJob() override { if (hits) heap::kfree(hits); if (buf) heap::kfree(buf); }

    void add(u32 i, const char* text, u64 len, u64 at, u64 end) {
        if (n >= MAX_HITS) { stop = true; return; }
        Hit& h = hits[n];
        h.node = i;
        h.line[0] = 0;
        h.mark = h.markLen = 0;
        if (text) tf::snippet(text, len, at, end, LEAD, h.line, SNIP, h.mark, h.markLen);
        asm volatile("" ::: "memory");
        n = n + 1;                       // окно читает строку только после этого
    }

    bool look(u32 i, const char* text, u64 len, const tf::Needle& q) {
        u64 end;
        i64 at = tf::find(text, len, 0, q, end);
        if (at < 0) return false;
        add(i, text, len, (u64)at, end);
        return true;
    }

    void plain(u32 i, const char* path, u64 size, const tf::Needle& q) {
        u64 keep = 0;
        for (u64 off = 0; off < size && !stop;) {
            i64 got = readPiece(path, off, buf + keep, PIECE);
            if (got <= 0) return;
            if (!off && tf::binary(buf, (u64)got < 4096 ? (u64)got : 4096)) return;
            u64 have = keep + (u64)got;
            if (look(i, buf, have, q)) return;
            off += (u64)got;
            // Хвост остаётся: слово могло попасть на стык кусков.
            keep = have < OVERLAP ? have : OVERLAP;
            memmove(buf, buf + have - keep, keep);
        }
    }

    void document(u32 i, const char* path, u64 size, const tf::Needle& q, bool isPdf) {
        if (size > DOC_MAX) return;
        u8* d = static_cast<u8*>(heap::kmalloc(size));
        if (!d) return;
        u64 off = 0;
        while (off < size && !stop) {
            i64 got = readPiece(path, off, d + off, size - off < PIECE ? size - off : PIECE);
            if (got <= 0) break;
            off += (u64)got;
        }
        if (off == size && isPdf) pages(i, d, size, q);
        else if (off == size) {
            doc::Result r;
            u64 len = 0;
            u8* t = doc::convert(d, size, scan.name(i), len, r);
            // YKTX: 12 байт заголовка с длиной текста, текст, дальше оформление.
            u64 text = t && len >= 12 ? (u64)t[8] | (u64)t[9] << 8 | (u64)t[10] << 16 | (u64)t[11] << 24 : 0;
            if (text && 12 + text <= len) look(i, (const char*)t + 12, text, q);
            if (t) heap::kfree(t);
        }
        heap::kfree(d);
    }

    void pages(u32 i, const u8* d, u64 size, const tf::Needle& q) {
        doc::pdf::Document* p = doc::pdf::Document::open(d, size);
        if (!p) return;
        for (int k = 0; k < p->pages() && !stop; ++k) {
            int len = p->text(k, buf, (int)PIECE);
            if (len > 0 && look(i, buf, (u64)len, q)) break;
        }
        delete p;
    }

    void run() override {
        hits = static_cast<Hit*>(heap::kmalloc(sizeof(Hit) * MAX_HITS));
        buf = static_cast<char*>(heap::kmalloc(PIECE + OVERLAP));
        if (!hits || !buf) return;
        tf::Needle q(what);
        FindJob* self = this;
        const tf::Needle* needle = &q;
        scan.run(root, false, stop, [self, needle](u32 i) { self->check(i, *needle); });
    }

    void check(u32 i, const tf::Needle& q) {
        const char* nm = scan.name(i);
        if (where != W_INSIDE && tf::contains(nm, q)) { add(i, nullptr, 0, 0, 0); return; }
        const ScanNode& s = scan.at(i);
        if (s.dir || where == W_NAMES || !s.size) return;
        if (hasExt(nm, ".zip") || hasExt(nm, ".gz") || hasExt(nm, ".xz") || hasExt(nm, ".img") || hasExt(nm, ".iso")) return;
        char path[1024];
        u64 size = s.size;
        scan.path(i, path, sizeof(path));
        if (hasExt(nm, ".pdf")) document(i, path, size, q, true);
        else if (doc::knownName(nm)) document(i, path, size, q, false);
        else plain(i, path, size, q);
    }
};

class FindWin : public Form {
public:
    TextField* what;
    Segmented* where;
    Button *bGo, *bDir;
    ListView* list;
    FindJob* job = nullptr;
    char dir[512];
    int shown = -1;
    bool wasDone = false;

    explicit FindWin(const char* at) : Form("Поиск в файлах", 860, 620) {
        minW = 560; minH = 360;
        if (at && at[0]) scopy(dir, at, sizeof(dir));
        else fs::pathOf(homeDir(), dir, sizeof(dir));
        FindWin* self = this;
        what = add(new TextField("Что искать"));
        scopy(what->icon, "search", 32);
        what->onEnter = [self]() { self->start(); };
        bGo = add(new Button("Найти", BTN_PRIMARY));
        bGo->onClick = [self]() { if (self->running()) self->job->stop = true; else self->start(); };
        where = add(new Segmented());
        where->add("Везде"); where->add("В именах"); where->add("Внутри файлов");
        bDir = add(new Button("", BTN_SECONDARY, "folder"));
        bDir->align = AL_LEFT;
        bDir->onClick = [self]() {
            fileDialog(self, FD_FOLDER, "Где искать", self->dir, "", [self](const char* p) {
                if (!p || !p[0]) return;
                scopy(self->dir, p, sizeof(self->dir));
                self->bDir->setText(self->dir);
            });
        };
        bDir->setText(dir);
        list = add(new ListView());
        list->rowH = 58;
        scopy(list->emptyIcon, "search", 32);
        scopy(list->emptyText, "Что ищем?", 96);
        scopy(list->emptySub, "Смотрю имена и содержимое: тексты, Word, Excel, PDF.", 128);
        list->count = [self]() { return self->job ? self->job->n : 0; };
        list->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->row(p, i, r, sel, hov); };
        list->onActivate = [self](int i) { self->open(i); };
        list->onContext = [self](int i, int x, int y) { self->menu(i, x, y); };
        layout();
        setFocus(what);
        setTimer(100);
    }
    ~FindWin() override { bgRelease(job); }

    bool running() const { return job && !job->finished(); }

    void start() {
        if (!what->length()) return;
        bgRelease(job);
        job = new FindJob;
        scopy(job->root, dir, sizeof(job->root));
        scopy(job->what, what->value(), sizeof(job->what));
        job->where = where->selected;
        list->reset();
        scopy(list->emptyText, "Ищу", 96);
        list->emptySub[0] = 0;
        shown = -1; wasDone = false;
        bGo->setText("Стоп");
        if (!bgStart(job)) { bgRelease(job); job = nullptr; bGo->setText("Найти"); }
        invalidate();
    }

    void onTimer() override {
        Form::onTimer();
        if (!job || wasDone) return;
        if (job->finished()) {
            wasDone = true;
            bGo->setText("Найти");
            if (!job->n) { scopy(list->emptyText, "Ничего не нашлось", 96); scopy(list->emptySub, "Попробуйте другое слово или папку выше.", 128); }
        }
        shown = job->n;
        invalidate();
    }

    void layout() override {
        int w = clientW(), h = clientH();
        what->setRect(Rect(16, 14, w - 32 - 120, 40));
        bGo->setRect(Rect(w - 16 - 108, 14, 108, 40));
        where->setRect(Rect(16, 64, 360, 36));
        bDir->setRect(Rect(388, 64, w - 404, 36));
        list->setRect(Rect(16, 112, w - 32, h - 112 - 40));
    }

    void paintContent(Painter& p) override {
        if (!job) return;
        char t[160];
        int k = 0;
        auto put = [&](const char* s) { s = locale::part(s); while (*s && k < 158) t[k++] = *s++; };
        auto num = [&](u32 v) { char d[12]; int q = 0; do { d[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) t[k++] = d[--q]; };
        put("Просмотрено: "); num(job->scan.seen); put(", найдено: "); num((u32)job->n);
        if (job->n >= MAX_HITS) put(" (показаны первые)");
        t[k] = 0;
        p.textIn(Rect(18, clientH() - 34, clientW() - 36, 28), t, fonts().small, theme().textDim, AL_LEFT | AL_VCENTER);
    }

    void row(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        const Hit& h = job->hits[i];
        if (sel || hov) p.fillRound(r.inset(2), RADIUS_S, sel ? t.accentSoft : t.hover);
        fs::Node look = {};
        scopy(look.name, job->scan.name(h.node), sizeof(look.name));
        look.isDir = job->scan.at(h.node).dir;
        p.icon(fileArt(&look), 32, r.x + 10, r.y + (r.h - 32) / 2);
        char full[1024];
        job->scan.path(h.node, full, sizeof(full));
        int x = r.x + 54, w = r.w - 66;
        int nw = imin(textWidth(fonts().bodySemi, look.name), w * 6 / 10);
        p.textIn(Rect(x, r.y + 7, nw, 22), look.name, fonts().bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        char* cut = full;
        for (char* c = full; *c; ++c) if (*c == '/') cut = c;
        if (cut != full) *cut = 0;
        p.textIn(Rect(x + nw + 12, r.y + 7, w - nw - 12, 22), full, fonts().small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (!h.line[0]) { p.textIn(Rect(x, r.y + 30, w, 20), "Совпало имя", fonts().small, t.textFaint, AL_LEFT | AL_VCENTER); return; }
        Painter::State st = p.save();
        p.clipRect(Rect(x, r.y + 28, w, 24));
        int a = textWidth(fonts().small, h.line, h.mark), b = textWidth(fonts().small, h.line + h.mark, h.markLen);
        p.fillRound(Rect(x + a - 2, r.y + 30, b + 4, 20), 3, withAlpha(t.accent, 70));
        p.textIn(Rect(x, r.y + 30, w + 2000, 20), h.line, fonts().small, t.text, AL_LEFT | AL_VCENTER);
        p.restore(st);
    }

    fs::Node* nodeOf(int i, char* path, int cap) {
        if (!job || i < 0 || i >= job->n) return nullptr;
        job->scan.path(job->hits[i].node, path, cap);
        return fs::lookup(path, nullptr);
    }
    void open(int i) {
        char p[1024];
        if (fs::Node* f = nodeOf(i, p, sizeof(p))) openFile(f);
        else notify("Поиск в файлах", "Этого файла уже нет.", "search", N_WARN);
    }
    void menu(int i, int x, int y) {
        static const MenuItem mi[] = {
            { "Открыть", "folder-open", "Enter", 1, false, false },
            { "Показать в папке", "folder", nullptr, 2, false, false },
            { "Копировать путь", "link", nullptr, 3, false, false },
        };
        FindWin* self = this;
        showMenu(this, x, y, mi, 3, [self, i](int id) {
            char p[1024];
            if (id == 1) { self->open(i); return; }
            fs::Node* f = self->nodeOf(i, p, sizeof(p));
            if (!f) return;
            if (id == 3) copyPathOf(f);
            else if (id == 2 && f->parent) openFile(f->parent);
        });
    }
};
}

Window* launchFind(const char* arg) {
    FindWin* w = new FindWin(arg);
    w->setIcon("app-files");
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}
}
