// ЫвакОС - Диспетчер задач.
#include "../ui/locale.hpp"
#include "applist.hpp"
#include "fileutil.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/hwinfo.hpp"
#include "../sched/sched.hpp"
#include "../apps/process.hpp"
#include "../mem/pmm.hpp"
#include "../mem/heap.hpp"
#include "../cpu/pit.hpp"
#include "../lib/string.h"
#include "../mem/meminfo.hpp"

namespace yvak::desk {
namespace {
constexpr int HIST = 60;

class TaskMgr : public Form {
public:
    Segmented* tabs;
    ListView* list;
    Button* endTask;
    int tab = 0;

    struct Row { Window* w; int slot; int thread; };
    Row rows[96];
    int nrows = 0;

    u64 lastTicks[64];
    int pct[64];
    u64 lastTotal = 0;
    u8 cpuHist[HIST], memHist[HIST];
    int nh = 0;

    TaskMgr() : Form("Диспетчер задач", 900, 620) {
        minW = 640; minH = 420;
        TaskMgr* self = this;
        tabs = add(new Segmented());
        tabs->add("Приложения"); tabs->add("Потоки"); tabs->add("Производительность");
        tabs->onChange = [self](int i) { self->tab = i; self->rebuild(); self->layout(); };
        list = add(new ListView());
        list->rowH = 44;
        list->headerH = 36;
        list->count = [self]() { return self->nrows; };
        list->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->paintRow(p, i, r, sel, hov); };
        list->paintHeader = [self](Painter& p, Rect r) { self->paintHeader(p, r); };
        list->onSelect = [self](int) { self->updateButtons(); };
        list->onActivate = [self](int i) { self->activate(i); };
        endTask = add(new Button("Снять задачу", BTN_DANGER, "x"));
        endTask->onClick = [self]() { self->kill(); };
        for (int i = 0; i < 64; ++i) { lastTicks[i] = 0; pct[i] = 0; }
        for (int i = 0; i < HIST; ++i) { cpuHist[i] = 0; memHist[i] = 0; }
        sample();
        setTimer(1000);
        rebuild();
        layout();
    }

    void layout() override {
        int w = clientW(), h = clientH();
        tabs->r = Rect(16, 16, 480, 40);
        list->visible = tab != 2;
        list->r = Rect(16, 72, w - 32, h - 72 - 70);
        endTask->visible = tab == 0;
        endTask->r = Rect(w - 16 - 180, h - 16 - 42, 180, 42);
        invalidate();
    }

    void sample() {
        u64 total = 0;
        int n = sched::threadCount();
        u64 now[64];
        for (int i = 0; i < n && i < 64; ++i) { sched::ThreadInfo ti; now[i] = sched::info(i, &ti) ? ti.ticks : 0; total += now[i]; }
        u64 dt = total - lastTotal;
        int idlePct = 0;
        for (int i = 0; i < n && i < 64; ++i) {
            u64 d = now[i] - lastTicks[i];
            pct[i] = dt ? (int)(d * 100 / dt) : 0;
            lastTicks[i] = now[i];
            if (i == 0) idlePct = pct[i];
        }
        lastTotal = total;
        (void)idlePct;
        int load = hw::loadNow();
        for (int i = 1; i < HIST; ++i) { cpuHist[i - 1] = cpuHist[i]; memHist[i - 1] = memHist[i]; }
        cpuHist[HIST - 1] = (u8)iclamp(load, 0, 100);
        memHist[HIST - 1] = (u8)iclamp(meminfo::usedPct(), 0, 100);
        if (nh < HIST) ++nh;
    }

    void rebuild() {
        nrows = 0;
        if (tab == 0) {
            for (int i = 0; i < wm::count() && nrows < 96; ++i) {
                Window* w = wm::at(i);
                if (w->dead || (w->flags & (WF_POPUP | WF_SHELL | WF_NOTASKBAR))) continue;
                rows[nrows++] = { w, -1, -1 };
            }
        } else if (tab == 1) {
            for (int i = 0; i < sched::threadCount() && nrows < 96; ++i) {
                sched::ThreadInfo ti;
                if (sched::info(i, &ti)) rows[nrows++] = { nullptr, -1, i };
            }
        }
        if (list->selected >= nrows) list->selected = nrows - 1;
        updateButtons();
        invalidate();
    }

    void updateButtons() { endTask->enabled = tab == 0 && list->selected >= 0 && list->selected < nrows; }

    void activate(int i) {
        if (tab == 0 && rows[i].w) { wm::restore(rows[i].w); wm::focus(rows[i].w); }
    }

    void kill() {
        int i = list->selected;
        if (i < 0 || i >= nrows || !rows[i].w) return;
        Window* w = rows[i].w;
        if (w == this) return;

        w->destroy();
        notify("Диспетчер задач", "Задача снята.", "app-taskmgr", N_INFO);
        rebuild();
    }

    void onTimer() override {
        Form::onTimer();
        sample();
        rebuild();
    }

    void paintHeader(Painter& p, Rect r) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        if (tab == 0) {
            p.text(r.x + 52, r.y + 8, "Окно", F.bold, t.textDim);
            p.textIn(Rect(r.right() - 260, r.y, 120, r.h), "Состояние", F.bold, t.textDim, AL_LEFT | AL_VCENTER);
            p.textIn(Rect(r.right() - 130, r.y, 110, r.h), "Память", F.bold, t.textDim, AL_RIGHT | AL_VCENTER);
        } else {
            p.text(r.x + 16, r.y + 8, "№", F.bold, t.textDim);
            p.text(r.x + 64, r.y + 8, "Поток", F.bold, t.textDim);
            p.textIn(Rect(r.right() - 360, r.y, 80, r.h), "Вес", F.bold, t.textDim, AL_RIGHT | AL_VCENTER);
            p.textIn(Rect(r.right() - 270, r.y, 200, r.h), "ЦП", F.bold, t.textDim, AL_LEFT | AL_VCENTER);
            p.textIn(Rect(r.right() - 70, r.y, 60, r.h), "Время", F.bold, t.textDim, AL_RIGHT | AL_VCENTER);
        }
        p.fill(Rect(r.x, r.bottom() - 2, r.w, 2), t.ink);
    }

    void paintRow(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Rect rr = r.inset(2, 2);
        if (sel) { p.fillRound(rr, RADIUS_S, mix(t.window, t.accent, 60)); p.strokeRound(rr, RADIUS_S, 2, t.ink); }
        else if (hov) p.fillRound(rr, RADIUS_S, t.hover);
        Row& row = rows[i];
        if (tab == 0) {
            Window* w = row.w;
            p.icon(w->icon[0] ? w->icon : "app-program", 28, r.x + 12, r.y + 8);
            p.textIn(Rect(r.x + 52, r.y, r.w - 330, r.h), w->title, F.bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            const char* st = w->minimized ? "свёрнуто" : w == wm::active() ? "активно" : "открыто";
            p.textIn(Rect(r.right() - 260, r.y, 120, r.h), st, F.small, w == wm::active() ? t.accent : t.textDim, AL_LEFT | AL_VCENTER);
            char b[24]; sizeText((u64)w->surf.w * w->surf.h * 4, b);
            p.textIn(Rect(r.right() - 130, r.y, 110, r.h), b, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
        } else {
            sched::ThreadInfo ti;
            if (!sched::info(row.thread, &ti)) return;
            char b[16]; int k = 0, v = row.thread; char tt[8]; int q = 0; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) b[k++] = tt[--q]; b[k] = 0;
            p.text(r.x + 16, r.y + 12, b, F.body, t.textDim);
            const char* name = ti.name && ti.name[0] ? ti.name : "без имени";
            int slot = process::slotOfOwner(ti.owner);
            if (slot >= 0 && process::slotRunning(slot)) name = programTitle(process::slotName(slot));
            if (row.thread == 0) name = "бездействие (idle)";
            p.textIn(Rect(r.x + 64, r.y, r.w - 460, r.h), name, F.bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            k = 0; v = ti.weight; q = 0; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) b[k++] = tt[--q]; b[k] = 0;
            p.textIn(Rect(r.right() - 360, r.y, 80, r.h), b, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
            int pc = row.thread < 64 ? pct[row.thread] : 0;
            Rect bar(r.right() - 270, r.y + 16, 150, 12);
            p.fillRound(bar, 6, t.window);
            if (pc > 0) p.fillRound(Rect(bar.x, bar.y, imax(12, bar.w * pc / 100), 12), 6, row.thread == 0 ? t.success : t.accent);
            p.strokeRound(bar, 6, 1.5f, t.ink);
            k = 0; v = pc; q = 0; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) b[k++] = tt[--q]; b[k++] = '%'; b[k] = 0;
            p.textIn(Rect(r.right() - 112, r.y, 40, r.h), b, F.small, t.text, AL_RIGHT | AL_VCENTER);
            u64 sec = ti.ticks / (pit::hz() ? pit::hz() : 1000);
            k = 0; u64 s2 = sec; q = 0; do { tt[q++] = (char)('0' + s2 % 10); s2 /= 10; } while (s2); while (q) b[k++] = tt[--q]; b[k++] = ' '; b[k++] = (char)0xD1; b[k++] = (char)0x81; b[k] = 0;
            p.textIn(Rect(r.right() - 70, r.y, 60, r.h), b, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
        }
    }

    void graph(Painter& p, Rect r, const u8* h, Color c, const char* title, const char* value) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fillRound(r.offset(5, 5), RADIUS_S, t.hardShadow);
        p.fillRound(r, RADIUS_S, t.card);
        p.strokeRound(r, RADIUS_S, 2, t.ink);
        p.text(r.x + 18, r.y + 14, title, F.sub, t.text);
        p.textIn(Rect(r.right() - 220, r.y + 12, 200, 26), value, F.title, c, AL_RIGHT | AL_VCENTER);
        Rect g(r.x + 18, r.y + 52, r.w - 36, r.h - 70);
        for (int i = 1; i < 4; ++i) p.hline(g.x, g.y + g.h * i / 4, g.w, t.divider);
        p.strokeRound(g, 4, 1.5f, withAlpha(t.ink, 100));

        int bw = imax(2, g.w / HIST);
        for (int i = 0; i < HIST; ++i) {
            int v = h[i];
            int bh = g.h * v / 100;
            if (bh <= 0) continue;
            Rect b(g.x + i * g.w / HIST + 1, g.bottom() - bh, bw - 2, bh);
            p.fill(b, c);
            p.fill(Rect(b.x, b.y, b.w, 2), t.ink);
        }
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        if (tab == 2) {
            int w = clientW() - 32;
            char v[48];
            int load = cpuHist[HIST - 1];
            char tt[8]; int q = 0, k = 0, x = load; do { tt[q++] = (char)('0' + x % 10); x /= 10; } while (x); while (q) v[k++] = tt[--q]; v[k++] = '%'; v[k] = 0;
            graph(p, Rect(16, 72, w, 220), cpuHist, t.accent, "Процессор", v);
            u64 used = meminfo::used();
            char a[24], b[24]; sizeText(used, a); sizeText(pmm::totalBytes(), b);
            k = 0; for (const char* c = a; *c; ++c) v[k++] = *c; v[k++] = ' '; v[k++] = '/'; v[k++] = ' '; for (const char* c = b; *c; ++c) v[k++] = *c; v[k] = 0;
            graph(p, Rect(16, 312, w, 200), memHist, rgb(0x22AFC4), "Память", v);
            const hw::Cpu& c = hw::cpu();
            char line[160]; k = 0;
            auto add = [&](const char* s) { s = ui::locale::part(s); for (; *s && k < 150; ++s) line[k++] = *s; };
            add(c.brand[0] ? c.brand : "x86-64"); add("   •   куча ядра: ");
            sizeText(heap::usedBytes(), a); add(a); add(" из "); sizeText(heap::totalBytes(), a); add(a);
            add("   •   кадров/с: ");
            int f = wm::fps(); q = 0; do { tt[q++] = (char)('0' + f % 10); f /= 10; } while (f); while (q) line[k++] = tt[--q];
            line[k] = 0;
            p.textIn(Rect(16, 528, w, 30), line, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        } else {
            char s[64]; int k = 0;
            const char* pre = tab == 0 ? "Окон: " : "Потоков: ";
            for (const char* c = pre; *c; ++c) s[k++] = *c;
            int v = nrows; char tt[8]; int q = 0; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) s[k++] = tt[--q];
            s[k] = 0;
            p.textIn(Rect(16, clientH() - 58, 300, 42), s, F.body, t.textDim, AL_LEFT | AL_VCENTER);
        }
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (e.down && e.key == keyboard::K_DELETE && tab == 0) { kill(); return true; }
        return false;
    }
};
}

Window* launchTaskmgr(const char*) {
    TaskMgr* t = new TaskMgr();
    t->centerOn(nullptr);
    wm::add(t, true);
    return t;
}
}
