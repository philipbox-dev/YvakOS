// ЫвакОС - Карта диска: что занимает место (прямоугольники площадью по размеру) и
// одинаковые файлы с уборкой лишних копий.
#include <bearssl_hash.h>
#include "../drivers/keyboard.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include "../ui/dialogs.hpp"
#include "../ui/locale.hpp"
#include "../ui/widgets.hpp"
#include "applist.hpp"
#include "bgjob.hpp"
#include "filescan.hpp"
#include "fileundo.hpp"
#include "fileutil.hpp"
#include "treemap.hpp"

namespace yvak::desk {
namespace {
constexpr u64 PIECE = 1u << 20;
constexpr u64 HEAD = 16 * 1024;           // сначала сравниваю начала, это отсеивает почти всё
constexpr u64 DUP_MIN = 4096;             // мельче искать незачем: места не вернёт
constexpr int MAX_BOX = 240;
constexpr int GAP = 2;
constexpr int MAX_INNER = 60;             // столько вложенного рисую внутри папки
constexpr int CAP_H = 42;                 // место под имя и размер папки

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

struct Same { u32 node; u32 group; u8 sum[32]; bool pick; };

struct MapJob : BgJob {
    char root[512];
    FileScan scan;
    bool dups = false;
    Same* same = nullptr;                  // только файлы, у которых есть двойник
    u32 nsame = 0;
    volatile u64 readBytes = 0;
    u8* buf = nullptr;

    ~MapJob() override { if (same) heap::kfree(same); if (buf) heap::kfree(buf); }

    void run() override {
        if (!scan.run(root, !dups, stop)) return;
        if (dups) findSame();
        else scan.sumUp();
    }

    bool hash(Same& s, u64 upTo) {
        char path[1024];
        scan.path(s.node, path, sizeof(path));
        u64 size = scan.at(s.node).size, want = size < upTo ? size : upTo;
        br_sha256_context c;
        br_sha256_init(&c);
        for (u64 off = 0; off < want && !stop;) {
            i64 got = readPiece(path, off, buf, want - off < PIECE ? want - off : PIECE);
            if (got <= 0) return false;
            br_sha256_update(&c, buf, (u64)got);
            off += (u64)got;
            readBytes = readBytes + (u64)got;
        }
        br_sha256_out(&c, s.sum);
        return !stop;
    }

    // Оставляет только соседей с одинаковым размером (и суммой, если withSum).
    void keepRuns(bool withSum) {
        const FileScan& sc = scan;
        auto cmp = [&sc, withSum](const Same& a, const Same& b) {
            u64 x = sc.at(a.node).size, y = sc.at(b.node).size;
            if (x != y) return x > y ? -1 : 1;
            return withSum ? memcmp(a.sum, b.sum, 32) : 0;
        };
        sortHeap(same, nsame, [&](const Same& a, const Same& b) { int c = cmp(a, b); return c ? c < 0 : a.node < b.node; });
        u32 o = 0, group = 0;
        for (u32 i = 0; i < nsame;) {
            u32 k = i + 1;
            while (k < nsame && !cmp(same[i], same[k])) ++k;
            if (k - i > 1) { for (u32 j = i; j < k; ++j) { same[o] = same[j]; same[o++].group = group; } ++group; }
            i = k;
        }
        nsame = o;
    }

    void hashAll(u64 upTo) {
        u32 o = 0;
        for (u32 i = 0; i < nsame && !stop; ++i) if (hash(same[i], upTo)) same[o++] = same[i];
        nsame = stop ? 0 : o;
    }

    void findSame() {
        u32 files = 0;
        for (u32 i = 1; i < scan.size(); ++i) files += !scan.at(i).dir && scan.at(i).size >= DUP_MIN;
        same = static_cast<Same*>(heap::kmalloc(sizeof(Same) * (files + 1)));
        buf = static_cast<u8*>(heap::kmalloc(PIECE));
        if (!same || !buf) return;
        for (u32 i = 1; i < scan.size(); ++i) if (!scan.at(i).dir && scan.at(i).size >= DUP_MIN) same[nsame++] = Same{ i, 0, {}, false };
        keepRuns(false);
        hashAll(HEAD);
        keepRuns(true);
        hashAll(~0ull);
        keepRuns(true);
        for (u32 i = 1; i < nsame; ++i) same[i].pick = same[i].group == same[i - 1].group;
    }
};

class MapWin : public Form {
public:
    Segmented* mode;
    Button *bDir, *bUp, *bScan, *bTrash;
    ListView* list;
    MapJob* job = nullptr;
    char dir[512];
    bool ready = false;
    u32 cur = 0;
    int hover = -1, nbox = 0;
    u32 boxNode[MAX_BOX];                  // 0 - всё мелкое вместе
    u64 boxSize[MAX_BOX];
    tmap::Box box[MAX_BOX];
    struct Inner { tmap::Box b; u32 node; };
    doc::Vec<Inner> inner;                 // содержимое папок, чтобы видеть его не заходя

    explicit MapWin(const char* at) : Form("Карта диска", 980, 680) {
        minW = 620; minH = 420;
        if (at && at[0]) scopy(dir, at, sizeof(dir));
        else fs::pathOf(homeDir(), dir, sizeof(dir));
        MapWin* self = this;
        mode = add(new Segmented());
        mode->add("Что занимает место"); mode->add("Одинаковые файлы");
        mode->onChange = [self](int) { self->start(); };
        bUp = add(new Button("", BTN_ICON, "arrow-up"));
        bUp->onClick = [self]() { self->up(); };
        bDir = add(new Button("", BTN_SECONDARY, "folder"));
        bDir->align = AL_LEFT;
        bDir->onClick = [self]() {
            fileDialog(self, FD_FOLDER, "Что посмотреть", self->dir, "", [self](const char* p) {
                if (p && p[0]) { scopy(self->dir, p, sizeof(self->dir)); self->start(); }
            });
        };
        bScan = add(new Button("", BTN_ICON, "refresh-cw"));
        bScan->onClick = [self]() { self->start(); };
        bTrash = add(new Button("Убрать отмеченные", BTN_DANGER, "trash-2"));
        bTrash->onClick = [self]() { self->askTrash(); };
        list = add(new ListView());
        list->rowH = 40;
        list->count = [self]() { return self->ready && self->job->dups ? (int)self->job->nsame : 0; };
        list->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->row(p, i, r, sel, hov); };
        list->onPress = [self](int i, int b) { if (b == BTN_LEFT && i >= 0) { self->job->same[i].pick = !self->job->same[i].pick; self->invalidate(); } };
        list->onActivate = [self](int i) { self->openAt(self->job->same[i].node); };
        layout();
        setTimer(100);
        start();
    }
    ~MapWin() override { bgRelease(job); }

    bool dups() const { return mode->selected == 1; }

    void start() {
        bgRelease(job);
        job = new MapJob;
        scopy(job->root, dir, sizeof(job->root));
        job->dups = dups();
        ready = false; cur = 0; hover = -1; nbox = 0;
        bDir->setText(dir);
        list->reset();
        list->visible = dups();
        bTrash->visible = bUp->visible = false;
        scopy(list->emptyText, "Сравниваю файлы", 96);
        if (!bgStart(job)) { bgRelease(job); job = nullptr; }
        layout();
        invalidate();
    }

    void onTimer() override {
        Form::onTimer();
        if (!job || ready) return;
        if (job->finished()) {
            ready = true;
            if (!job->nsame) scopy(list->emptyText, "Одинаковых файлов нет", 96);
            bTrash->visible = dups() && job->nsame > 0;
            enter(0);
        }
        invalidate();
    }

    void layout() override {
        int w = clientW(), h = clientH();
        mode->setRect(Rect(16, 14, 400, 38));
        bUp->setRect(Rect(428, 14, 38, 38));
        int x = bUp->visible ? 474 : 428;
        bDir->setRect(Rect(x, 14, w - x - 62, 38));
        bScan->setRect(Rect(w - 54, 14, 38, 38));
        list->setRect(Rect(16, 64, w - 32, h - 64 - 58));
        bTrash->setRect(Rect(w - 16 - 210, h - 48, 210, 38));
        place();
    }
    Rect area() const { return Rect(16, 64, clientW() - 32, clientH() - 64 - 44); }

    // Непустые дети папки, большие впереди. Буфер из кучи.
    u32* bySize(const ScanNode& d, u32& n) const {
        const FileScan& sc = job->scan;
        u32* all = static_cast<u32*>(heap::kmalloc(sizeof(u32) * (d.count + 1)));
        n = 0;
        if (!all) return nullptr;
        for (u32 i = 0; i < d.count; ++i) if (sc.at(d.first + i).size) all[n++] = d.first + i;
        sortHeap(all, n, [&sc](u32 a, u32 b) { return sc.at(a).size > sc.at(b).size; });
        return all;
    }

    void enter(u32 node) {
        if (!ready || job->dups) return;
        cur = node;
        hover = -1;
        nbox = 0;
        bUp->visible = cur != FileScan::ROOT;
        const FileScan& sc = job->scan;
        const ScanNode& d = sc.at(cur);
        u32 n;
        u32* all = bySize(d, n);
        if (!all) return;
        u64 rest = 0;
        for (u32 i = 0; i < n; ++i) {
            // Полоски тоньше точки не видно и не нажать: всё мелкое идёт одним местом.
            u64 s = sc.at(all[i]).size;
            if (nbox < MAX_BOX - 1 && s >= d.size / 2000) { boxNode[nbox] = all[i]; boxSize[nbox++] = s; }
            else rest += s;
        }
        if (rest) {
            int k = nbox++;
            for (; k > 0 && boxSize[k - 1] < rest; --k) { boxSize[k] = boxSize[k - 1]; boxNode[k] = boxNode[k - 1]; }
            boxSize[k] = rest; boxNode[k] = 0;
        }
        heap::kfree(all);
        char p[1024];
        sc.path(cur, p, sizeof(p));
        bDir->setText(p);
        layout();
        invalidate();
    }
    void place() {
        Rect a = area();
        inner.clear();
        if (!nbox) return;
        tmap::layout(boxSize, nbox, tmap::Box{ a.x, a.y, a.w, a.h }, box);
        for (int i = 0; i < nbox; ++i) if (boxNode[i]) placeInner(box[i], job->scan.at(boxNode[i]));
    }
    void placeInner(tmap::Box b, const ScanNode& d) {
        if (!d.dir || !d.count || b.w < 90 || b.h < CAP_H + 40) return;
        u32 n;
        u32* all = bySize(d, n);
        if (!all) return;
        u64 size[MAX_INNER];
        tmap::Box out[MAX_INNER];
        int k = 0;
        for (; k < MAX_INNER && (u32)k < n; ++k) size[k] = job->scan.at(all[k]).size;
        tmap::layout(size, k, tmap::Box{ b.x + 5, b.y + CAP_H, b.w - 10 - GAP, b.h - CAP_H - 5 - GAP }, out);
        for (int i = 0; i < k; ++i) inner.push(Inner{ out[i], all[i] });
        heap::kfree(all);
    }
    void up() { if (ready && cur) enter(job->scan.at(cur).parent); }

    Color tint(u32 i) const {
        if (!i) return rgb(0x9AA0A8);
        fs::Node look = {};
        scopy(look.name, job->scan.name(i), sizeof(look.name));
        look.isDir = job->scan.at(i).dir;
        return fileTint(&look);
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        Rect a = area();
        char s[200], z[32];
        int k = 0;
        s[0] = 0;
        auto put = [&](const char* x) { x = locale::part(x); while (*x && k < 198) s[k++] = *x++; s[k] = 0; };
        auto num = [&](u64 v) { char d[24]; int q = 0; do { d[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q && k < 198) s[k++] = d[--q]; s[k] = 0; };
        if (job && !ready) {
            put("Просмотрено: "); num(job->scan.seen);
            if (job->readBytes) { put(", прочитано "); sizeText(job->readBytes, z); put(z); }
            if (!dups()) p.textIn(a, s, fonts().sub, t.textDim, AL_CENTER | AL_VCENTER);
        } else if (job && dups()) {
            u64 waste = 0; u32 n = 0;
            for (u32 i = 0; i < job->nsame; ++i) if (job->same[i].pick) { waste += job->scan.at(job->same[i].node).size; ++n; }
            if (job->nsame) { put("Отмечено: "); num(n); put(", освободится "); sizeText(waste, z); put(z); }
        } else if (job) {
            for (int i = 0; i < nbox; ++i) paintBox(p, i);
            for (u64 i = 0; i < inner.size(); ++i) {
                Rect r(inner[i].b.x, inner[i].b.y, inner[i].b.w - 1, inner[i].b.h - 1);
                if (r.w < 3 || r.h < 3) continue;
                p.fill(r, mix(tint(inner[i].node), rgb(0xFFFFFF), 60));
                if (r.w > 60 && r.h > 20)
                    p.textIn(Rect(r.x + 5, r.y + 2, r.w - 8, 16), job->scan.name(inner[i].node), fonts().caption, rgb(0x161B26), AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            }
            if (!nbox) p.textIn(a, "Здесь пусто", fonts().sub, t.textDim, AL_CENTER | AL_VCENTER);
            u32 i = hover >= 0 ? boxNode[hover] : cur;
            u64 total = job->scan.at(cur).size, size = hover >= 0 ? boxSize[hover] : total;
            if (hover >= 0 && !i) put("Всё мелкое вместе"); else if (hover >= 0) put(job->scan.name(i)); else put("Всего здесь");
            put(": "); sizeText(size, z); put(z);
            if (hover >= 0 && total) { put(", "); num(size * 100 / total); put("%"); }
        }
        int w = clientW() - 36 - (bTrash->visible ? 226 : 0);
        p.textIn(Rect(18, clientH() - 40, w, 32), s, fonts().body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    void paintBox(Painter& p, int i) {
        const Theme& t = theme();
        Rect r(box[i].x, box[i].y, box[i].w - GAP, box[i].h - GAP);
        if (r.w <= 0 || r.h <= 0) return;
        Color c = tint(boxNode[i]);
        p.fillRound(r, 4, i == hover ? mix(c, rgb(0xFFFFFF), 70) : c);
        if (r.w > 8 && r.h > 8) p.strokeRound(r, 4, i == hover ? 2.5f : 1.2f, t.ink);
        if (r.w < 56 || r.h < 24) return;
        const char* name = boxNode[i] ? job->scan.name(boxNode[i]) : "Мелочь";
        Color ink = rgb(0x161B26);
        p.textIn(Rect(r.x + 7, r.y + 4, r.w - 12, 18), name, fonts().bodySemi, ink, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (r.h < 44) return;
        char z[32];
        sizeText(boxSize[i], z);
        p.textIn(Rect(r.x + 7, r.y + 23, r.w - 12, 16), z, fonts().small, ink, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    void onMouseContent(const MouseEvent& e) override {
        if (!ready || dups()) return;
        int h = -1;
        for (int i = 0; i < nbox && e.type != MOUSE_LEAVE; ++i)
            if (Rect(box[i].x, box[i].y, box[i].w, box[i].h).contains(e.x, e.y)) { h = i; break; }
        if (h != hover) { hover = h; invalidate(); }
        if (e.type != MOUSE_DOWN || h < 0 || !boxNode[h]) return;
        u32 node = boxNode[h];
        if (e.button == BTN_LEFT && job->scan.at(node).dir) { enter(node); return; }
        MapWin* self = this;
        Point sp = toScreen(e.x, e.y);
        static const MenuItem mi[] = {
            { "Открыть", "folder-open", nullptr, 1, false, false },
            { "Показать в папке", "folder", nullptr, 2, false, false },
        };
        showMenu(this, sp.x, sp.y, mi, 2, [self, node](int id) { if (id) self->openAt(node, id == 2); });
    }
    bool onKeyContent(const KeyEvent& e) override {
        if (e.down && e.key == keyboard::K_BACKSPACE && ready && cur) { up(); return true; }
        return false;
    }

    void openAt(u32 node, bool folder = false) {
        char p[1024];
        job->scan.path(node, p, sizeof(p));
        fs::Node* f = fs::lookup(p, nullptr);
        if (folder && f) f = f->parent;
        if (f) openFile(f);
        else notify("Карта диска", "Этого файла уже нет.", "folder", N_WARN);
    }

    void row(Painter& p, int i, Rect r, bool, bool hov) {
        const Theme& t = theme();
        const Same& s = job->same[i];
        // Одинаковые файлы стоят группой: фон групп чередуется.
        if (s.group & 1) p.fill(r, withAlpha(t.text, 10));
        if (hov) p.fillRound(r.inset(2), RADIUS_S, t.hover);
        Rect c(r.x + 12, r.y + 10, 20, 20);
        p.fillRound(c, 5, s.pick ? t.accent : t.window);
        p.strokeRound(c, 5, 2, t.ink);
        if (s.pick) p.iconCentered("check", 14, c, rgb(0xFFFFFF));
        char full[1024], z[32];
        job->scan.path(s.node, full, sizeof(full));
        sizeText(job->scan.at(s.node).size, z);
        int nw = imin(textWidth(fonts().bodySemi, job->scan.name(s.node)), r.w * 4 / 10);
        p.textIn(Rect(r.x + 44, r.y, nw, r.h), job->scan.name(s.node), fonts().bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(r.x + 56 + nw, r.y, r.w - nw - 160, r.h), full, fonts().small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(r.right() - 100, r.y, 88, r.h), z, fonts().small, t.textDim, AL_RIGHT | AL_VCENTER);
    }

    // Хоть одна копия в каждой группе обязана остаться.
    bool wholeGroupPicked() const {
        for (u32 i = 0; i < job->nsame;) {
            u32 k = i; bool all = true;
            for (; k < job->nsame && job->same[k].group == job->same[i].group; ++k) all = all && job->same[k].pick;
            if (all) return true;
            i = k;
        }
        return false;
    }
    void askTrash() {
        if (!ready || !job->nsame) return;
        if (wholeGroupPicked()) { messageBox(this, "Одинаковые файлы", "В одной из групп отмечены все копии. Снимите отметку хотя бы с одной.", "ОК", DLG_WARN, nullptr); return; }
        MapWin* self = this;
        messageBox(this, "Одинаковые файлы", "Отмеченные копии уйдут в Корзину. По одной из каждой группы останется.", "Убрать|Отмена", DLG_QUESTION, [self](int r) { if (r == 0) self->trash(); });
    }
    void trash() {
        u32 done = 0, kept = 0;
        {
            UndoGroup group("Удаление");
            for (u32 i = 0; i < job->nsame; ++i) {
                if (!job->same[i].pick) continue;
                char p[1024];
                job->scan.path(job->same[i].node, p, sizeof(p));
                fs::Node* f = fs::lookup(p, nullptr);
                // Файл успели изменить: это уже не копия.
                bool same = f && !f->isDir && fs::sizeOf(f) == job->scan.at(job->same[i].node).size && f->mtime == job->scan.at(job->same[i].node).mtime;
                if (same && fs::canChange(f, fs::UID_USER) && trashReaches(f) && moveToTrash(f)) ++done; else ++kept;
            }
        }
        if (done) trashedNote("Лишние копии");
        if (kept) notify("Карта диска", "Часть копий осталась: изменены, защищены или лежат на диске без Корзины.", "trash-2", N_WARN);
        start();
    }
};
}

Window* launchDiskMap(const char* arg) {
    MapWin* w = new MapWin(arg);
    w->setIcon("app-files");
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}
}
