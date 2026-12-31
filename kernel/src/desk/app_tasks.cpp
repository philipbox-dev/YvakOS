// ЫвакОС - Задачи: списки дел со сроками и напоминаниями.
#include "../ui/locale.hpp"
#include "applist.hpp"
#include "tasksdata.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/rtc.hpp"
#include "../ui/editor.hpp"
#include "../ui/dialogs.hpp"
#include "../audio/audio.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
using namespace data;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

enum View { V_MYDAY, V_PLANNED, V_STAR, V_ALL, V_DONE, V_INBOX, V_LISTS };

class Tasks : public Form {
public:
    NavList* nav;
    TextField* add_;
    ListView* list;
    Button* newList;

    bool detail = false;
    u32 selId = 0;
    TextField* dTitle;
    TextEditor* dNotes;
    Button *dToday, *dTomorrow, *dWeek, *dNoDue, *dMyDay, *dStar, *dDel, *dClose;
    TextField* dDue;
    TextField* dRemind;
    Button* dSetRemind;
    int view = V_MYDAY;
    int rows[MAX_TASKS];
    int nrows = 0;
    int doneStart = -1;

    Tasks() : Form("Задачи", 1120, 700) {
        minW = 760; minH = 480;
        Tasks* self = this;
        nav = add(new NavList());
        nav->itemH = 40;
        rebuildNav();
        nav->onSelect = [self](int i) { self->view = i < V_LISTS ? i : V_LISTS + (i - V_LISTS - 1); if (i >= V_LISTS) self->view = V_LISTS + (i - V_LISTS - 1); self->closeDetail(); self->refresh(); };
        newList = add(new Button("Новый список", BTN_SECONDARY, "plus"));
        newList->onClick = [self]() { self->createList(); };
        add_ = add(new TextField("Новая задача"));
        scopy(add_->icon, "plus", 32);
        add_->onEnter = [self]() { self->addFromField(); };
        list = add(new ListView());
        list->rowH = 58;
        scopy(list->emptyText, "Задач пока нет", 96);
        scopy(list->emptyIcon, "list-checks", 32);
        scopy(list->emptySub, "Впишите задачу в поле сверху и нажмите Enter", 128);
        list->count = [self]() { return self->nrows; };
        list->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->paintRow(p, i, r, sel, hov); };
        list->onSelect = [self](int i) { if (i >= 0) self->openDetail(self->taskAt(i)->id); };
        list->onActivate = [self](int i) { self->toggleDone(i); };
        list->onContext = [self](int i, int x, int y) { self->context(i, x, y); };
        list->onKeyExtra = [self](const KeyEvent& e) {
            if (!e.down) return false;
            int s = self->list->selected;
            if (s < 0) return false;
            if (e.key == ' ') { self->toggleDone(s); return true; }
            if (e.key == keyboard::K_DELETE) { self->deleteTask(self->taskAt(s)->id); return true; }
            return false;
        };

        dTitle = add(new TextField("Название"));
        dTitle->font = fonts().sub;
        dTitle->onChange = [self]() { Task* t = self->sel(); if (t) { scopy(t->title, self->dTitle->value(), sizeof(t->title)); save(); self->list->invalidate(); } };
        dNotes = add(new TextEditor());
        dNotes->spell = true;
        dNotes->border = true;
        dNotes->padding = 12;
        scopy(dNotes->placeholder, "Заметки к задаче…", 96);
        dNotes->onChange = [self]() { Task* t = self->sel(); if (t) { int n = imin(self->dNotes->length(), (int)sizeof(t->notes) - 1); memcpy(t->notes, self->dNotes->text(), (u64)n); t->notes[n] = 0; save(); } };
        dToday = add(new Button("Сегодня", BTN_SECONDARY));
        dTomorrow = add(new Button("Завтра", BTN_SECONDARY));
        dWeek = add(new Button("Через неделю", BTN_SECONDARY));
        dNoDue = add(new Button("", BTN_ICON, "x"));
        dToday->onClick = [self]() { self->setDue(today()); };
        dTomorrow->onClick = [self]() { self->setDue(today() + 1); };
        dWeek->onClick = [self]() { self->setDue(today() + 7); };
        dNoDue->onClick = [self]() { self->setDue(0); };
        dDue = add(new TextField("ДД.ММ.ГГГГ"));
        dDue->onEnter = [self]() { self->parseDue(); };
        dRemind = add(new TextField("ЧЧ:ММ"));
        dRemind->onEnter = [self]() { self->setRemind(); };
        dSetRemind = add(new Button("Напомнить", BTN_PRIMARY, "bell"));
        dSetRemind->onClick = [self]() { self->setRemind(); };
        dMyDay = add(new Button("Мой день", BTN_SECONDARY, "sun"));
        dMyDay->onClick = [self]() { Task* t = self->sel(); if (t) { t->myDay = !t->myDay; save(); self->syncDetail(); self->refresh(); } };
        dStar = add(new Button("Важное", BTN_SECONDARY, "star"));
        dStar->onClick = [self]() { Task* t = self->sel(); if (t) { t->star = !t->star; save(); self->syncDetail(); self->refresh(); } };
        dDel = add(new Button("Удалить задачу", BTN_DANGER, "trash-2"));
        dDel->onClick = [self]() { Task* t = self->sel(); if (t) self->deleteTask(t->id); };
        dClose = add(new Button("", BTN_ICON, "x"));
        dClose->onClick = [self]() { self->closeDetail(); };
        setTimer(1000);
        refresh();
        layout();
        setFocus(add_);
    }

    void rebuildNav() {
        int sel = nav->selected;
        nav->n = 0;
        nav->add("Мой день", "sun");
        nav->add("Запланированные", "calendar-days");
        nav->add("Важные", "star");
        nav->add("Все", "list");
        nav->add("Выполненные", "circle-check");
        nav->add("Задачи", "house");
        nav->add("Мои списки", nullptr, true);
        for (int i = 0; i < listCount(); ++i) nav->add(listName(i), "list-todo");
        nav->selected = iclamp(sel, 0, nav->n - 1);
        if (nav->items[nav->selected].header) nav->selected = 0;
        updateBadges();
    }

    void updateBadges() {
        int myDay = 0, planned = 0, star = 0;
        int t = today();
        for (int i = 0; i < taskCount(); ++i) {
            Task* k = task(i);
            if (k->done) continue;
            if (k->myDay || (k->due && k->due <= t)) ++myDay;
            if (k->due) ++planned;
            if (k->star) ++star;
        }
        auto put = [&](int idx, int v) { char* b = nav->items[idx].badge; if (!v) { b[0] = 0; return; } int k = 0; char tt[8]; int q = 0; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) b[k++] = tt[--q]; b[k] = 0; };
        put(0, myDay); put(1, planned); put(2, star);
    }

    Task* taskAt(int row) { return task(rows[row]); }
    Task* sel() { return selId ? findTask(selId) : nullptr; }

    bool inView(Task* k) {
        int t = today();
        switch (view) {
            case V_MYDAY: return (k->myDay || (k->due && k->due <= t)) && (!k->done || k->doneAt / 86400 == (u32)t);
            case V_PLANNED: return k->due && !k->done;
            case V_STAR: return k->star && !k->done;
            case V_ALL: return !k->done;
            case V_DONE: return k->done;
            case V_INBOX: return k->list < 0;
            default: return k->list == view - V_LISTS;
        }
    }

    void refresh() {
        nrows = 0;

        for (int pass = 0; pass < 2; ++pass) {
            if (pass == 1) doneStart = nrows;
            int start = nrows;
            for (int i = 0; i < taskCount(); ++i) {
                Task* k = task(i);
                if (!inView(k) || k->done != (pass == 1)) continue;
                rows[nrows++] = i;
            }
            for (int a = start + 1; a < nrows; ++a) {
                int x = rows[a], b = a - 1;
                auto key = [&](int idx) { Task* k = task(idx); return pass ? -(i64)k->doneAt : (k->due ? (i64)k->due : (i64)1 << 40) * 2 - (k->star ? 1 : 0); };
                while (b >= start && key(rows[b]) > key(x)) { rows[b + 1] = rows[b]; --b; }
                rows[b + 1] = x;
            }
        }
        if (doneStart == nrows) doneStart = -1;
        list->selected = -1;
        for (int i = 0; i < nrows; ++i) if (task(rows[i])->id == selId) list->selected = i;
        updateBadges();
        nav->invalidate();
        invalidate();
    }

    void addFromField() {
        if (!add_->length()) return;
        int lst = view >= V_LISTS ? view - V_LISTS : -1;
        Task* t = addTask(add_->value(), lst);
        if (!t) { messageBox(this, "Задачи", "Слишком много задач - удалите выполненные.", "ОК", DLG_WARN, nullptr); return; }
        if (view == V_MYDAY) t->myDay = true;
        if (view == V_STAR) t->star = true;
        if (view == V_PLANNED) t->due = today();
        save();
        add_->setText("");
        audio::play(audio::SND_CLICK);
        refresh();
    }

    void toggleDone(int row) {
        Task* t = taskAt(row);
        t->done = !t->done;
        t->doneAt = t->done ? nowLocal() : 0;
        if (t->done) audio::play(audio::SND_DONE);
        save();
        refresh();
        syncDetail();
    }

    void deleteTask(u32 id) {
        if (selId == id) closeDetail();
        removeTask(id);
        refresh();
    }

    void createList() {
        Tasks* self = this;
        inputBox(this, "Новый список", "Название списка", "Новый список", [self](const char* name) {
            if (!name[0]) return;
            int i = addList(name);
            if (i < 0) return;
            self->rebuildNav();
            self->nav->selected = V_LISTS + 1 + i;
            self->view = V_LISTS + i;
            self->refresh();
            self->layout();
        }, "Создать");
    }

    void context(int row, int x, int y) {
        if (row < 0) return;
        Task* t = taskAt(row);
        MenuItem mi[] = {
            { t->done ? "Вернуть в работу" : "Выполнено", "circle-check", "Пробел", 1, false, false },
            { t->star ? "Убрать из важных" : "Важное", "star", nullptr, 2, false, false },
            { t->myDay ? "Убрать из \"Моего дня\"" : "В \"Мой день\"", "sun", nullptr, 3, false, false },
            { "Срок: сегодня", "calendar", nullptr, 4, false, false },
            { "Срок: завтра", "calendar", nullptr, 5, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Удалить", "trash-2", "Del", 6, false, false },
        };
        Tasks* self = this;
        u32 id = t->id;
        showMenu(this, x, y, mi, 7, [self, row, id](int c) {
            Task* k = findTask(id);
            if (!k) return;
            if (c == 1) self->toggleDone(row);
            else if (c == 2) k->star = !k->star;
            else if (c == 3) k->myDay = !k->myDay;
            else if (c == 4) k->due = today();
            else if (c == 5) k->due = today() + 1;
            else if (c == 6) { self->deleteTask(id); return; }
            save(); self->refresh(); self->syncDetail();
        });
    }

    void openDetail(u32 id) { selId = id; detail = true; syncDetail(); layout(); }
    void closeDetail() { detail = false; selId = 0; layout(); }

    void syncDetail() {
        Task* t = sel();
        Widget* ws[] = { dTitle, dNotes, dToday, dTomorrow, dWeek, dNoDue, dDue, dRemind, dSetRemind, dMyDay, dStar, dDel, dClose };
        for (Widget* w : ws) w->visible = detail && t;
        if (!t) return;
        if (strcmp(dTitle->value(), t->title)) dTitle->setText(t->title);
        if ((int)strlen(t->notes) != dNotes->length() || memcmp(t->notes, dNotes->text(), (u64)dNotes->length())) dNotes->setText(t->notes, -1);
        if (t->due) { int y, m, d; dayDate(t->due, y, m, d); char b[16] = { (char)('0' + d / 10), (char)('0' + d % 10), '.', (char)('0' + m / 10), (char)('0' + m % 10), '.', (char)('0' + y / 1000), (char)('0' + y / 100 % 10), (char)('0' + y / 10 % 10), (char)('0' + y % 10), 0 }; dDue->setText(b); }
        else dDue->setText("");
        if (t->remind) { u32 m = t->remind % 86400 / 60; char b[8] = { (char)('0' + m / 600), (char)('0' + m / 60 % 10), ':', (char)('0' + m % 60 / 10), (char)('0' + m % 10), 0 }; dRemind->setText(b); }
        else dRemind->setText("");
        dMyDay->checked = t->myDay; dMyDay->kind = t->myDay ? BTN_PRIMARY : BTN_SECONDARY;
        dStar->checked = t->star; dStar->kind = t->star ? BTN_PRIMARY : BTN_SECONDARY;
        invalidate();
    }

    void setDue(int day) { Task* t = sel(); if (!t) return; t->due = day; save(); syncDetail(); refresh(); }

    void parseDue() {
        const char* s = dDue->value();
        if (!s[0]) { setDue(0); return; }
        int v[3] = { 0, 0, 0 }, k = 0;
        for (; *s && k < 3; ++s) { if (*s >= '0' && *s <= '9') v[k] = v[k] * 10 + (*s - '0'); else if (v[k]) ++k; }
        int y = v[2] ? (v[2] < 100 ? 2000 + v[2] : v[2]) : rtc::local().year;
        if (v[1] < 1 || v[1] > 12 || v[0] < 1 || v[0] > rtc::daysInMonth(y, v[1])) { messageBox(this, "Срок", "Дата в виде ДД.ММ.ГГГГ, например 31.12.2026.", "ОК", DLG_WARN, nullptr); return; }
        setDue(dayOf(y, v[1], v[0]));
    }

    void setRemind() {
        Task* t = sel(); if (!t) return;
        const char* s = dRemind->value();
        if (!s[0]) { t->remind = 0; save(); syncDetail(); return; }
        int h = 0, m = 0; bool sec = false;
        for (; *s; ++s) { if (*s >= '0' && *s <= '9') { if (sec) m = m * 10 + (*s - '0'); else h = h * 10 + (*s - '0'); } else sec = true; }
        if (h > 23 || m > 59) { messageBox(this, "Напоминание", "Время в виде ЧЧ:ММ.", "ОК", DLG_WARN, nullptr); return; }
        int day = t->due ? t->due : today();
        u32 when = (u32)day * 86400 + (u32)(h * 3600 + m * 60);
        if (!t->due && when < nowLocal()) when += 86400;
        t->remind = when; t->reminded = false;
        save();
        syncDetail();
        notify("Напоминание поставлено", t->title, "bell", N_OK);
    }

    int sideW() const { return 260; }
    int detailW() const { return detail ? 380 : 0; }

    void layout() override {
        int w = clientW(), h = clientH();
        nav->r = Rect(10, 20, sideW() - 20, h - 90);
        newList->r = Rect(14, h - 60, sideW() - 28, 42);
        int mx = sideW() + 2, mw = w - mx - detailW();
        add_->r = Rect(mx + 28, 120, mw - 56, 48);
        list->r = Rect(mx + 20, 184, mw - 40, h - 184 - 10);
        if (detail) {
            int dx = w - detailW() + 22, dw = detailW() - 44;
            dClose->r = Rect(w - 52, 16, 38, 38);
            dTitle->r = Rect(dx, 64, dw, 46);
            dMyDay->r = Rect(dx, 124, (dw - 12) / 2, 40);
            dStar->r = Rect(dx + (dw - 12) / 2 + 12, 124, (dw - 12) / 2, 40);
            dToday->r = Rect(dx, 206, 100, 38);
            dTomorrow->r = Rect(dx + 108, 206, 96, 38);
            dWeek->r = Rect(dx + 212, 206, dw - 212 - 46, 38);
            dNoDue->r = Rect(dx + dw - 38, 206, 38, 38);
            dDue->r = Rect(dx, 252, dw, 40);
            dRemind->r = Rect(dx, 334, dw - 152, 40);
            dSetRemind->r = Rect(dx + dw - 140, 334, 140, 40);
            dNotes->setRect(Rect(dx, 400, dw, h - 400 - 76));
            dDel->r = Rect(dx, h - 60, dw, 42);
        }
        syncDetail();
        invalidate();
    }

    const char* viewTitle() const {
        static const char* T[] = { "Мой день", "Запланированные", "Важные", "Все задачи", "Выполненные", "Задачи" };
        return view < V_LISTS ? T[view] : listName(view - V_LISTS);
    }

    void paintRow(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Task* k = taskAt(i);
        Rect rr(r.x + 2, r.y + 4, r.w - 10, r.h - 8);
        if (doneStart == i && i > 0) {  }
        if (sel) { p.fillRound(rr.offset(4, 4), RADIUS_S, t.hardShadow); }
        p.fillRound(rr, RADIUS_S, sel ? mix(t.card, t.accent, 50) : (hov ? t.hover : t.card));
        p.strokeRound(rr, RADIUS_S, 2, sel ? t.ink : withAlpha(t.ink, k->done ? 60 : 120));

        Rect cb(rr.x + 16, rr.y + (rr.h - 24) / 2, 24, 24);
        if (k->done) {
            p.fillRound(cb, 12, t.success);
            p.strokeRound(cb, 12, 2, t.ink);
            p.line(cb.x + 6.5f, cb.y + 12.5f, cb.x + 10.5f, cb.y + 16.5f, 2.4f, rgb(0xFFFFFF));
            p.line(cb.x + 10.5f, cb.y + 16.5f, cb.x + 17.5f, cb.y + 8, 2.4f, rgb(0xFFFFFF));
        } else {
            p.fillRound(cb, 12, t.window);
            p.strokeRound(cb, 12, 2, t.ink);
        }
        int tx = cb.right() + 16;
        Color tc = k->done ? t.textFaint : t.text;
        bool meta = k->due || k->remind || (view >= V_ALL && k->list >= 0) || k->notes[0];
        int ty = meta ? rr.y + 6 : rr.y;
        int th = meta ? 24 : rr.h;
        p.textIn(Rect(tx, ty, rr.right() - tx - 50, th), k->title, F.bodyMed, tc, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (k->done) {
            int tw = imin(textWidth(F.bodyMed, k->title), rr.right() - tx - 50);
            p.fill(Rect(tx, ty + th / 2, tw, 2), t.textFaint);
        }
        if (meta) {
            char m[160]; int n = 0;
            auto add = [&](const char* s) { s = ui::locale::part(s); for (; *s && n < 150; ++s) m[n++] = *s; };
            if (k->due) {
                char d[32]; dayText(k->due, d);
                add("Срок: "); add(d);
            }
            if (k->remind) { if (n) add("  ·  "); add("напомнить в "); u32 mm = k->remind % 86400 / 60; char b[8] = { (char)('0' + mm / 600), (char)('0' + mm / 60 % 10), ':', (char)('0' + mm % 60 / 10), (char)('0' + mm % 10), 0 }; add(b); }
            if (view >= V_ALL && view < V_LISTS && k->list >= 0) { if (n) add("  ·  "); add(listName(k->list)); }
            if (k->notes[0]) { if (n) add("  ·  "); add("есть заметки"); }
            m[n] = 0;
            bool late = k->due && k->due < today() && !k->done;
            p.textIn(Rect(tx, rr.y + 30, rr.right() - tx - 50, 20), m, F.caption, late ? t.danger : t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }

        p.icon("star", 20, rr.right() - 38, rr.y + (rr.h - 20) / 2, k->star ? t.warning : t.textFaint);
        if (k->star) p.fillCircle(rr.right() - 28.0f, rr.y + rr.h / 2.0f, 3, t.warning);
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fill(Rect(0, 0, sideW(), clientH()), t.sidebar);
        p.fill(Rect(sideW(), 0, 2, clientH()), t.ink);
        int mx = sideW() + 30;
        p.text(mx, 28, viewTitle(), F.headerBold, t.text);

        char sub[96]; int k = 0;
        if (view == V_MYDAY) {
            rtc::DateTime d = rtc::local();
            for (const char* c = rtc::weekdayName(d.weekday); *c; ++c) sub[k++] = *c;
            sub[k++] = ','; sub[k++] = ' ';
            if (d.day >= 10) sub[k++] = (char)('0' + d.day / 10);
            sub[k++] = (char)('0' + d.day % 10); sub[k++] = ' ';
            for (const char* c = rtc::monthName(d.month); *c; ++c) sub[k++] = *c;
        } else {
            int open = 0; for (int i = 0; i < nrows; ++i) if (!taskAt(i)->done) ++open;
            const char* a = "Открытых задач: "; for (; *a; ++a) sub[k++] = *a;
            char tt[8]; int q = 0, v = open; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) sub[k++] = tt[--q];
        }
        sub[k] = 0;
        p.text(mx + 2, 76, sub, F.body, t.textDim);
        if (detail && sel()) {
            int dx = clientW() - detailW();
            p.fill(Rect(dx, 0, 2, clientH()), t.ink);
            p.fill(Rect(dx + 2, 0, detailW() - 2, clientH()), t.sidebar);
            p.text(dx + 22, 22, "Подробности", F.sub, t.text);
            p.text(dx + 22, 180, "Срок", F.bold, t.text);
            p.text(dx + 22, 308, "Напоминание", F.bold, t.text);
            p.text(dx + 22, 380 - 4, "Заметки", F.bold, t.text);
            Task* tk = sel();
            if (tk->created) {
                char b[48] = "Создана: "; int l = (int)strlen(b);
                rtc::DateTime d = rtc::fromEpoch(tk->created);
                b[l++] = (char)('0' + d.day / 10); b[l++] = (char)('0' + d.day % 10); b[l++] = '.'; b[l++] = (char)('0' + d.month / 10); b[l++] = (char)('0' + d.month % 10); b[l] = 0;
                p.textIn(Rect(dx + 22, clientH() - 96, detailW() - 44, 24), b, F.caption, t.textFaint, AL_LEFT | AL_VCENTER);
            }
        }
    }

    void onTimer() override {
        Form::onTimer();

        updateBadges();
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (e.down && (e.mods & keyboard::M_CTRL) && e.key == 'n') { setFocus(add_); return true; }
        return false;
    }
    void onEscape() override { if (detail) closeDetail(); }
};
}

Window* launchTasks(const char*) {
    data::load();
    Tasks* t = new Tasks();
    t->centerOn(nullptr);
    wm::add(t, true);
    return t;
}
}
