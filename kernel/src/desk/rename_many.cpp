// ЫвакОС - переименование пачкой: шаблон, замена куска имени, номера. Новые имена видны
// сразу, столкновения помечены, всё отменяется одним Ctrl+Z.
#include "../drivers/rtc.hpp"
#include "../lib/string.h"
#include "../ui/dialogs.hpp"
#include "../ui/locale.hpp"
#include "../ui/widgets.hpp"
#include "applist.hpp"
#include "fileclip.hpp"
#include "fileundo.hpp"
#include "fileutil.hpp"
#include "renamer.hpp"

namespace yvak::desk {
namespace {
constexpr int MAX_FILES = 1024;
enum Verdict : u8 { V_SAME, V_OK, V_BAD, V_TAKEN };

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
int toInt(const char* s) { int v = 0; for (; *s >= '0' && *s <= '9' && v < 1000000; ++s) v = v * 10 + (*s - '0'); return v; }

struct Item {
    char from[256], to[256];
    Verdict verdict;
};

class RenameWin : public Form {
public:
    char dir[1024];
    Item* items;
    int n = 0, good = 0, bad = 0;
    TextField *pattern, *find, *with, *start;
    Dropdown* letters;
    ListView* list;
    Button *ok, *cancel;
    Fn<void()> after;

    RenameWin(fs::Node* const* files, int count, Fn<void()> done)
        : Form("Переименовать несколько", 820, 600, WF_DIALOG | WF_RESIZE), after(done) {
        minW = 640; minH = 420;
        items = new Item[(u64)count];
        fs::pathOf(files[0]->parent, dir, sizeof(dir));
        for (int i = 0; i < count; ++i) scopy(items[n++].from, files[i]->name, 256);
        RenameWin* self = this;
        auto field = [&](const char* hint, const char* value) {
            TextField* f = add(new TextField(hint));
            f->setText(value);
            f->onChange = [self]() { self->plan(); };
            return f;
        };
        pattern = field("Шаблон", "[имя]");
        find = field("Найти в имени", "");
        with = field("Заменить на", "");
        start = field("Номер с", "1");
        letters = add(new Dropdown());
        letters->add("Буквы как есть"); letters->add("все маленькие"); letters->add("ВСЕ БОЛЬШИЕ");
        letters->onChange = [self](int) { self->plan(); };
        list = add(new ListView());
        list->rowH = 32;
        list->count = [self]() { return self->n; };
        list->paintRow = [self](Painter& p, int i, Rect r, bool, bool hov) { self->row(p, i, r, hov); };
        cancel = add(new Button("Отмена"));
        cancel->onClick = [self]() { self->close(); };
        ok = add(new Button("Переименовать", BTN_PRIMARY));
        ok->onClick = [self]() { self->apply(); };
        layout();
        setFocus(pattern);
        plan();
    }
    ~RenameWin() override { delete[] items; }

    void onEscape() override { close(); }

    void plan() {
        rtc::DateTime d = rtc::local();
        char date[16];
        int k = 0;
        auto num = [&](int v, int w) { for (int p = w == 4 ? 1000 : 10; p; p /= 10) date[k++] = (char)('0' + v / p % 10); };
        num(d.year, 4); date[k++] = '-'; num(d.month, 2); date[k++] = '-'; num(d.day, 2); date[k] = 0;
        ren::Rule r;
        r.pattern = pattern->value(); r.find = find->value(); r.with = with->value();
        r.start = toInt(start->value());
        r.digits = 1;
        for (int v = r.start + n - 1; v >= 10; v /= 10) ++r.digits;
        r.letters = (ren::Case)letters->selected;
        fs::Node* folder = fs::lookup(dir, nullptr);
        good = bad = 0;
        for (int i = 0; i < n; ++i) {
            Item& it = items[i];
            fs::Node* f = folder ? fs::find(folder, it.from) : nullptr;
            bool fine = f && ren::make(r, it.from, f->isDir, i, date, it.to, sizeof(it.to)) && fs::validName(it.to);
            it.verdict = !fine ? V_BAD : !strcmp(it.from, it.to) ? V_SAME : V_OK;
        }
        for (int i = 0; i < n; ++i) if (items[i].verdict == V_OK && taken(folder, i)) items[i].verdict = V_TAKEN;
        for (int i = 0; i < n; ++i) { good += items[i].verdict == V_OK; bad += items[i].verdict >= V_BAD; }
        ok->enabled = good && !bad;
        invalidate();
    }
    // Имя занято соседом по пачке или файлом, который остаётся на месте.
    bool taken(fs::Node* folder, int i) const {
        for (int j = 0; j < n; ++j) if (j != i && !strcmp(items[j].to, items[i].to)) return true;
        fs::Node* there = fs::find(folder, items[i].to);
        if (!there || !strcmp(there->name, items[i].from)) return false;
        for (int j = 0; j < n; ++j) if (!strcmp(items[j].from, there->name)) return items[j].verdict != V_OK;
        return true;
    }

    // Сначала все уходят на временные имена: иначе "1 -> 2, 2 -> 3" упёрлось бы само в себя.
    void apply() {
        plan();
        if (!good || bad) return;
        fs::Node* folder = fs::lookup(dir, nullptr);
        int failed = 0;
        {
            UndoGroup group("Переименование");
            for (int pass = 0; pass < 2; ++pass) for (int i = 0; i < n; ++i) {
                Item& it = items[i];
                if (it.verdict != V_OK) continue;
                char tmp[32] = ".ren-0000";
                for (int v = i, k = 8; k > 4; --k, v /= 10) tmp[k] = (char)('0' + v % 10);
                fs::Node* f = fs::find(folder, pass ? tmp : it.from);
                char was[1400];
                if (f) fs::pathOf(f, was, sizeof(was));
                if (f && fs::rename(f, pass ? it.to : tmp)) { undoMoved("Переименование", was, f); continue; }
                ++failed;
                if (pass && f) fs::rename(f, it.from);
                it.verdict = V_BAD;
            }
        }
        if (failed) notify("Переименование", "Часть файлов диск не дал переименовать.", "pencil", N_WARN);
        else notify("Переименование", "Готово. Ctrl+Z вернёт прежние имена.", "pencil", N_OK);
        Fn<void()> done = after;
        close();
        done();
    }

    void layout() override {
        int w = clientW(), h = clientH(), half = (w - 44) / 2;
        pattern->setRect(Rect(16, 14, w - 32 - 330, 40));
        start->setRect(Rect(w - 16 - 318, 14, 110, 40));
        letters->setRect(Rect(w - 16 - 196, 14, 196, 40));
        find->setRect(Rect(16, 64, half, 40));
        with->setRect(Rect(28 + half, 64, half, 40));
        list->setRect(Rect(16, 140, w - 32, h - 140 - 66));
        ok->setRect(Rect(w - 16 - 170, h - 52, 170, 38));
        cancel->setRect(Rect(w - 16 - 170 - 122, h - 52, 110, 38));
    }
    void paintContent(Painter& p) override {
        const Theme& t = theme();
        p.textIn(Rect(18, 108, clientW() - 36, 26), "В шаблоне: [имя] прежнее имя, [N] номер, [дата] сегодня. Расширение остаётся своё.",
                 fonts().small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (bad) p.textIn(Rect(18, clientH() - 48, clientW() - 330, 30), "Есть занятые или пустые имена", fonts().body, t.danger, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    void row(Painter& p, int i, Rect r, bool hov) {
        const Theme& t = theme();
        const Item& it = items[i];
        if (hov) p.fillRound(r.inset(1), RADIUS_S, t.hover);
        int half = r.w / 2;
        p.textIn(Rect(r.x + 10, r.y, half - 30, r.h), it.from, fonts().body, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.iconCentered("arrow-right", 16, Rect(r.x + half - 18, r.y, 20, r.h), t.textFaint);
        Color c = it.verdict >= V_BAD ? t.danger : it.verdict == V_SAME ? t.textFaint : t.text;
        const char* s = it.verdict == V_BAD ? "Так назвать нельзя" : it.to;
        p.textIn(Rect(r.x + half + 12, r.y, half - 20, r.h), s, it.verdict == V_OK ? fonts().bodySemi : fonts().body, c, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
};
}

void renameMany(Window* owner, fs::Node* const* files, int n, Fn<void()> after) {
    if (n < 1 || !files[0]->parent) return;
    RenameWin* w = new RenameWin(files, imin(n, MAX_FILES), after);
    w->owner = owner;
    w->centerOn(owner);
    wm::add(w, true);
}
}
