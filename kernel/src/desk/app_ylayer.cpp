// ЫвакОС - окно "ЫвакЛейер": список звуковых файлов, качество, упаковка по очереди.
#include "applist.hpp"
#include "fileutil.hpp"
#include "ylpack.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include "../ui/dialogs.hpp"
#include "../apps/shell.hpp"
#include "../ui/locale.hpp"

namespace yvak::desk {
namespace {
constexpr int MAX_FILES = 256, POLL_MS = 150, ROW = 52;
constexpr struct { const char* name; int quality; bool exact; const char* about; } MODES[] = {
    { "Голос",       media::yl::QUALITY_VOICE, false, "Самый маленький файл: лекции, подкасты, книги." },
    { "Обычное",     media::yl::QUALITY_USUAL, false, "Музыка на каждый день, обычно меньше MP3." },
    { "Высокое",     media::yl::QUALITY_HIGH,  false, "С запасом, для хороших наушников." },
    { "Без потерь",  media::yl::QUALITY_USUAL, true,  "Два слоя: распаковывается бит в бит. Второй слой потом можно снять." },
};
constexpr int NMODES = sizeof(MODES) / sizeof(MODES[0]);

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int l = (int)strlen(d); if (l < cap) scopy(d + l, s, cap - l); }

enum State : u8 { WAITING, WORKING, READY, FAILED };
struct Item {
    char* path;
    State state;
    u64 before, after;
    const char* error;
    const char* name() const { const char* n = path; for (const char* c = path; *c; ++c) if (*c == '/') n = c + 1; return n; }
};

class LayerWin : public Form {
public:
    Item items[MAX_FILES];
    int count = 0, current = -1;
    PackJob* job = nullptr;
    ListView* list;
    Segmented* mode;
    Button *go, *add_, *clear;

    LayerWin() : Form("ЫвакЛейер", 720, 560) {
        minW = 600; minH = 420;
        LayerWin* self = this;
        mode = add(new Segmented());
        for (const auto& m : MODES) mode->add(m.name);
        mode->selected = cfgInt("ylayer.mode", 1);
        if (mode->selected < 0 || mode->selected >= NMODES) mode->selected = 1;
        mode->onChange = [self](int i) { setCfgInt("ylayer.mode", i); self->invalidate(); };
        list = add(new ListView());
        list->rowH = ROW;
        scopy(list->emptyIcon, "layers", sizeof(list->emptyIcon));
        scopy(list->emptyText, "Перетащите сюда музыку", sizeof(list->emptyText));
        scopy(list->emptySub, "MP3, FLAC, WAV, Opus, M4A. Можно целой папкой", sizeof(list->emptySub));
        list->count = [self]() { return self->count; };
        list->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->row(p, i, r, sel, hov); };
        list->onActivate = [self](int i) { self->show(i); };
        add_ = add(new Button("Файлы", BTN_SECONDARY, "folder"));
        add_->onClick = []() { launch("files", shell::userHome()); };
        clear = add(new Button("Очистить", BTN_GHOST));
        clear->onClick = [self]() { if (!self->job) self->drop(); };
        go = add(new Button("Упаковать", BTN_PRIMARY, "layers"));
        go->onClick = [self]() { if (self->job) self->job->stop = true; else self->next(); self->sync(); };
        sync();
        layout();
        setTimer(POLL_MS);
    }
    ~LayerWin() override { if (job) { job->stop = true; bgRelease(job); job = nullptr; } drop(); }

    void drop() {
        for (int i = 0; i < count; ++i) heap::kfree(items[i].path);
        count = 0; current = -1;
        list->reset(); sync();
    }

    // Пути через перевод строки: из Файлов приходит сразу всё отмеченное.
    void takeAll(const char* s) {
        char p[YL_PATH];
        while (s && *s) {
            int n = 0;
            for (; *s && *s != '\n'; ++s) if (n < YL_PATH - 1) p[n++] = *s;
            if (*s) ++s;
            p[n] = 0;
            if (n) take(p);
        }
    }
    void take(const char* path) { fs::Node* f = fs::lookup(path, nullptr); if (f) tree(f, 0); sync(); }
    void tree(fs::Node* f, int depth) {
        if (f->isDir) {
            if (depth > 6) return;
            fs::list(f);
            for (fs::Node* c = f->firstChild; c && count < MAX_FILES; c = c->nextSibling) tree(c, depth + 1);
            return;
        }
        if (count >= MAX_FILES || !isAudio(f)) return;
        char p[YL_PATH];
        fs::pathOf(f, p, sizeof p);
        for (int i = 0; i < count; ++i) if (!strcmp(items[i].path, p)) return;
        const usize n = strlen(p) + 1;
        char* own = static_cast<char*>(heap::kmalloc(n));
        if (!own) return;
        memcpy(own, p, n);
        items[count++] = { own, WAITING, fs::sizeOf(f), 0, "" };
    }

    void next() {
        for (int i = 0; i < count; ++i) {
            if (items[i].state != WAITING) continue;
            job = new PackJob();
            if (!job) return;
            const auto& m = MODES[mode->selected];
            scopy(job->path, items[i].path, YL_PATH);
            job->quality = m.quality; job->exact = m.exact;
            current = i;
            items[i].state = WORKING;
            if (!bgStart(job)) { bgRelease(job); job = nullptr; items[i].state = FAILED; items[i].error = "Не запустилось"; }
            return;
        }
        current = -1;
    }

    void onTimer() override {
        Form::onTimer();
        if (!job) return;
        list->invalidate();
        if (!job->finished()) return;
        Item& it = items[current];
        const bool stopped = job->stop;
        it.state = job->ok ? READY : stopped ? WAITING : FAILED;
        it.error = job->error; it.after = job->after;
        bgRelease(job);
        job = nullptr; current = -1;
        if (!stopped) next();
        if (!job && !stopped) finished();
        sync();
    }
    void finished() {
        int good = 0, bad = 0;
        for (int i = 0; i < count; ++i) { good += items[i].state == READY; bad += items[i].state == FAILED; }
        if (!good && !bad) return;
        if (wm::active() != this) notify("ЫвакЛейер", bad ? "Упаковка закончена, не всё получилось." : "Упаковка закончена.", "layers", bad ? N_WARN : N_OK);
    }
    void sync() {
        bool waiting = false;
        for (int i = 0; i < count; ++i) waiting |= items[i].state == WAITING;
        go->setText(job ? "Остановить" : "Упаковать");
        go->enabled = job || waiting;
        mode->enabled = clear->enabled = !job;
        list->invalidate();
        invalidate();
    }
    void show(int i) { if (i >= 0 && i < count && items[i].state == READY) { char p[YL_PATH]; parent(items[i].path, p); launch("files", p); } }
    static void parent(const char* path, char* out) { scopy(out, path, YL_PATH); int k = (int)strlen(out); while (k > 1 && out[k - 1] != '/') --k; out[k > 1 ? k - 1 : 1] = 0; }

    void row(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        const Item& it = items[i];
        if (sel || hov) p.fillRound(Rect(r.x + 4, r.y + 2, r.w - 8, r.h - 4), 8, sel ? t.selected : t.hover);
        const char* icon = it.state == READY ? "circle-check" : it.state == FAILED ? "shield-alert" : "file-audio";
        p.icon(icon, 20, r.x + 16, r.y + (r.h - 20) / 2, it.state == READY ? t.success : it.state == FAILED ? t.danger : t.textDim);
        p.textIn(Rect(r.x + 48, r.y + 6, r.w - 250, 22), it.name(), fonts().body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        char s[96], z[32];
        sizeText(it.before, s);
        if (it.state == READY) { sizeText(it.after, z); scat(s, locale::part(" стало "), sizeof s); scat(s, z, sizeof s); }
        p.textIn(Rect(r.x + 48, r.y + 27, r.w - 250, 18), it.state == FAILED ? it.error : s, fonts().small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        Rect side(r.right() - 186, r.y, 170, r.h);
        if (it.state == WORKING && job) {
            Rect bar(side.x, side.y + side.h / 2 - 3, side.w, 6);
            p.fillRound(bar, 3, t.border);
            p.fillRound(Rect(bar.x, bar.y, bar.w * job->percent / 100, bar.h), 3, t.accent);
        } else if (it.state == READY && it.before) {
            char n[16]; int k = 16; n[--k] = 0; n[--k] = '%';
            u64 v = it.after * 100 / it.before;
            do { n[--k] = (char)('0' + v % 10); v /= 10; } while (v && k);
            p.textIn(side, n + k, fonts().bodySemi, t.text, AL_RIGHT | AL_VCENTER);
        }
    }

    void paintContent(Painter& p) override {
        p.textIn(Rect(20, 60, clientW() - 40, 22), MODES[mode->selected].about, fonts().small, theme().textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    void layout() override {
        const int w = clientW(), h = clientH();
        mode->r = Rect(20, 16, w - 40, 38);
        list->r = Rect(12, 92, w - 24, h - 92 - 68);
        add_->r = Rect(20, h - 56, 130, 40);
        clear->r = Rect(158, h - 56, 110, 40);
        go->r = Rect(w - 180, h - 56, 160, 40);
        invalidate();
    }
    int onDragOver(int, int, const DragData&) override { return job ? DROP_NONE : DROP_OPEN; }
    void onDrop(int, int, const DragData& d, int) override { for (int k = 0; k < d.count; ++k) take(d.paths[k]); requestFocus(); }
};
}

Window* launchYLayer(const char* arg) {
    LayerWin* w = new LayerWin();
    w->takeAll(arg);
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}
}
