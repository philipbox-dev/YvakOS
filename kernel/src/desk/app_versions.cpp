// ЫвакОС - окно "Прежние версии" одного файла: отложенные при сохранении (versions.cpp) и те,
// что лежат в резервных копиях (backups.cpp). Просмотр, возврат, сохранение рядом.
#include "applist.hpp"
#include "backups.hpp"
#include "fileutil.hpp"
#include "versions.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"
#include "../ui/dialogs.hpp"
#include "../ui/image.hpp"

namespace yvak::desk::versions {
namespace {
constexpr int MAX_LOCAL = 64, MAX_ROWS = MAX_LOCAL + backups::MAX_HISTORY, POLL_MS = 250, LINE_H = 19;
constexpr u64 SHOW_TEXT = 256u << 10;                      // больше на просмотр не нужно
constexpr const char* TMP = ".версия.tmp";

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int l = (int)strlen(d); if (l < cap) scopy(d + l, s, cap - l); }
const char* baseOf(const char* p) { const char* b = p; for (; *p; ++p) if (*p == '/') b = p + 1; return b; }

struct Row { u32 stamp, copy; u64 size; };                 // copy 0 - отложена при сохранении
enum Act { A_OPEN = 1, A_BACK, A_BESIDE };

class VersionsWin : public Form {
public:
    char path[1024];
    Row row[MAX_ROWS];
    int n = 0;
    bool asked = false, merged = false;
    ListView* list;
    Button *bBack, *bOpen, *bBeside, *bDrop;
    // просмотр
    char* text = nullptr;
    u64 textLen = 0;
    Surface pic;
    const char* hint = "";
    ScrollBar bar;
    // Версия достаётся из копии в фоне, дело закончим по таймеру.
    int waiting = 0;
    u32 waitSeq = 0, waitStamp = 0;
    char out[1100] = "";

    explicit VersionsWin(const char* p) : Form("Прежние версии", 860, 560) {
        minW = 660; minH = 400;
        scopy(path, p, sizeof(path));
        VersionsWin* self = this;
        list = add(new ListView());
        list->rowH = 48;
        scopy(list->emptyIcon, "history", sizeof(list->emptyIcon));
        scopy(list->emptyText, "Версий пока нет", sizeof(list->emptyText));
        scopy(list->emptySub, "Появятся, когда файл изменят", sizeof(list->emptySub));
        list->count = [self]() { return self->n; };
        list->paintRow = [self](Painter& q, int i, Rect r, bool sel, bool hov) { self->paintOne(q, i, r, sel, hov); };
        list->onSelect = [self](int) { self->show(); };
        list->onActivate = [self](int) { self->act(A_OPEN); };
        bBack = add(new Button("Вернуть", BTN_PRIMARY, "rotate-ccw"));
        bBack->onClick = [self]() { self->act(A_BACK); };
        bOpen = add(new Button("Открыть", BTN_SECONDARY, "eye"));
        bOpen->onClick = [self]() { self->act(A_OPEN); };
        bBeside = add(new Button("Сохранить рядом", BTN_SECONDARY, "copy-plus"));
        bBeside->onClick = [self]() { self->act(A_BESIDE); };
        bDrop = add(new Button("", BTN_ICON, "trash-2"));
        bDrop->onClick = [self]() {
            int i = self->list->selected;
            if (i < 0 || self->row[i].copy) return;
            drop(self->path, self->row[i].stamp);
            self->load();
        };
        load();
        layout();
        setTimer(POLL_MS);
        setFocus(list);
    }
    ~VersionsWin() override { clearShow(); }

    void load() {
        u32 keep = list->selected >= 0 && list->selected < n ? row[list->selected].stamp : 0;
        Item it[MAX_LOCAL];
        int k = versions::list(path, it, MAX_LOCAL);
        // Из копий остаются прежние строки, свои читаем заново.
        int m = 0;
        for (int i = 0; i < n; ++i) if (row[i].copy) row[m++] = row[i];
        n = m;
        for (int i = 0; i < k; ++i) insert({ it[i].stamp, 0, it[i].size });
        list->selected = n ? 0 : -1;
        for (int i = 0; i < n; ++i) if (row[i].stamp == keep) list->selected = i;
        show();
    }
    void insert(Row r) {
        if (n >= MAX_ROWS) return;
        // Одно и то же содержимое отложено здесь и лежит в копии: хватит одной строки.
        for (int i = 0; i < n; ++i) if (row[i].stamp == r.stamp && row[i].size == r.size) { if (row[i].copy) row[i] = r; return; }
        int i = n++;
        for (; i && row[i - 1].stamp < r.stamp; --i) row[i] = row[i - 1];
        row[i] = r;
    }
    void onTimer() override {
        Form::onTimer();
        if (waiting) {
            backups::State s = backups::state();
            if (s.seq != waitSeq) {
                int w = waiting;
                waiting = 0;
                if (s.trouble[0]) notify("Версия не открылась", s.trouble, "history", N_WARN);
                else finish(w);
                buttons();
                invalidate();
            }
            return;
        }
        if (merged) return;
        if (!asked) { backups::State s = backups::state(); if (!s.on || !s.here) merged = true; else asked = backups::history(path); return; }
        auto* p = new backups::Past[backups::MAX_HISTORY];
        int k = 0;
        if (backups::historyReady(path, p, k)) {
            merged = true;
            for (int i = 0; i < k; ++i) insert({ p[i].mtime, p[i].copy, p[i].size });
            load();
        }
        delete[] p;
    }

    // ---- просмотр ----
    void clearShow() {
        if (text) freeBytes(text);
        text = nullptr; textLen = 0;
        pic.release();
        bar = ScrollBar();
    }
    static bool looksText(const char* s, u64 len) {
        if (len > 8192) len = 8192;
        for (u64 i = 0; i < len; ++i) if ((u8)s[i] < 9) return false;
        return true;
    }
    void show() {
        clearShow();
        buttons();
        invalidate();
        int i = list->selected;
        if (i < 0) { hint = ""; return; }
        if (row[i].copy) { hint = "Эта версия лежит в резервной копии. Нажмите \"Открыть\"."; return; }
        u64 len;
        char* d = versions::read(path, row[i].stamp, len);
        if (!d) { hint = "Не прочиталось."; return; }
        if (isImageData(reinterpret_cast<u8*>(d), len)) {
            hint = decodeImage(reinterpret_cast<u8*>(d), len, pic) ? "" : "Картинка не открылась.";
            freeBytes(d);
            return;
        }
        if (!looksText(d, len)) { hint = "Просмотра для таких файлов нет. Нажмите \"Открыть\"."; freeBytes(d); return; }
        hint = "";
        text = d;
        textLen = len < SHOW_TEXT ? len : SHOW_TEXT;
        int lines = 1;
        for (u64 k = 0; k < textLen; ++k) lines += d[k] == '\n';
        bar.content = lines * LINE_H + 16;
        layout();
    }
    void buttons() {
        int i = list->selected;
        bool ok = i >= 0 && !waiting;
        bBack->enabled = bOpen->enabled = bBeside->enabled = ok;
        bDrop->enabled = ok && !row[i].copy;
    }

    // ---- дела ----
    // Версия сначала целиком ложится под временным именем, и только потом встаёт на место.
    void act(int what) {
        int i = list->selected;
        if (i < 0 || waiting) return;
        const Row r = row[i];
        waitStamp = r.stamp;
        {
            MutexGuard g(fs::treeLock());
            if (what == A_OPEN) {
                // Имя папки по времени версии: две открытые версии друг другу не мешают.
                char num[16]; int k = 15; num[k] = 0;
                for (u32 v = r.stamp; k && (v || k == 15); v /= 10) num[--k] = (char)('0' + v % 10);
                scopy(out, "/tmp/версии/", sizeof(out)); scat(out, num + k, sizeof(out));
                if (!fs::mkdirs(out)) return;
                scat(out, "/", sizeof(out)); scat(out, baseOf(path), sizeof(out));
            } else {
                scopy(out, path, sizeof(out));
                out[baseOf(path) - path] = 0;
                fs::Node* d = fs::lookup(out, nullptr);
                if (!d || !fs::canCreateIn(d, fs::UID_USER)) { notify("Прежние версии", "В эту папку писать нельзя.", "history", N_WARN); return; }
                scat(out, TMP, sizeof(out));
            }
            if (fs::Node* old = fs::lookup(out, nullptr)) fs::remove(old);
        }
        if (r.copy) {
            waitSeq = backups::state().seq;
            if (!backups::extract(path, r.copy, out)) { notify("Прежние версии", "Резервные копии сейчас заняты, попробуйте чуть позже.", "history", N_WARN); return; }
            waiting = what;
            buttons();
            invalidate();
            return;
        }
        u64 len;
        char* d = versions::read(path, r.stamp, len);
        bool ok = d && fs::writePath(out, d, len);
        if (d) freeBytes(d);
        if (!ok) { notify("Прежние версии", "Файл не записался. Проверьте, есть ли место на диске.", "history", N_WARN); return; }
        finish(what);
    }
    void finish(int what) {
        if (what == A_OPEN) { openPath(out); return; }
        fs::Node* f = fs::lookup(out, nullptr);
        if (!f) return;
        char name[256];
        scopy(name, baseOf(path), sizeof(name));
        if (what == A_BESIDE) {
            char when[32], stem[256], ext[64] = "", full[256];
            dateText(waitStamp, when);
            for (char* s = when; *s; ++s) if (*s == ':') *s = '-';
            scopy(stem, name, sizeof(stem));
            for (int k = (int)strlen(stem) - 1; k > 0; --k) if (stem[k] == '.') { if (strlen(stem + k) < sizeof(ext)) { scopy(ext, stem + k, sizeof(ext)); stem[k] = 0; } break; }
            // Имя в 255 байт: длинное режем, не разрывая букву.
            int room = 255 - (int)strlen(when) - (int)strlen(ext) - 12, l = (int)strlen(stem);
            if (l > room) { l = room; while (l && (stem[l] & 0xC0) == 0x80) --l; stem[l] = 0; }
            scopy(full, stem, sizeof(full)); scat(full, " (", sizeof(full)); scat(full, when, sizeof(full)); scat(full, ")", sizeof(full));
            fs::uniqueName(f->parent, full, ext, name, sizeof(name));
            if (fs::rename(f, name)) notify("Версия сохранена рядом", name, "history", N_OK);
            else notify("Прежние версии", "Файл не записался. Проверьте, есть ли место на диске.", "history", N_WARN);
            return;
        }
        fs::Node* now = fs::lookup(path, nullptr);
        if (now) {
            f->mode = now->mode;
            if (!fs::canChange(now, fs::UID_USER) || !moveToTrash(now)) {
                fs::remove(f);
                notify("Прежние версии", "Нынешний файл не удалось убрать в Корзину, поэтому всё осталось как было.", "history", N_WARN);
                return;
            }
        }
        if (!fs::rename(f, name)) { notify("Прежние версии", "Версия записана, но не переименовалась. Она лежит рядом.", "history", N_WARN); return; }
        notify("Версия возвращена", "Файл, который был до этого, лежит в Корзине.", "rotate-ccw", N_OK);
        load();
    }

    // ---- вид ----
    void layout() override {
        int w = clientW(), h = clientH();
        list->setRect(Rect(16, 60, 260, h - 60 - 64));
        bBack->setRect(Rect(w - 16 - 130, h - 52, 130, 38));
        bBeside->setRect(Rect(w - 16 - 130 - 198, h - 52, 190, 38));
        bOpen->setRect(Rect(w - 16 - 130 - 198 - 128, h - 52, 120, 38));
        bDrop->setRect(Rect(16, h - 52, 38, 38));
        Rect a = area();
        bar.track = Rect(a.right() - 12, a.y + 4, 8, a.h - 8);
        bar.view = a.h;
        bar.clamp();
    }
    Rect area() const { return Rect(288, 60, clientW() - 304, clientH() - 60 - 64); }
    void paintOne(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        if (sel) p.fillRound(r.inset(2), RADIUS_S, withAlpha(t.accent, 46));
        else if (hov) p.fillRound(r.inset(2), RADIUS_S, t.hover);
        char d[48], z[32];
        dateText(row[i].stamp, d);
        sizeText(row[i].size, z);
        p.textIn(Rect(r.x + 12, r.y + 5, r.w - 20, 20), d, fonts().bodySemi, t.text, AL_LEFT | AL_VCENTER);
        p.textIn(Rect(r.x + 12, r.y + 25, r.w - 110, 18), row[i].copy ? "Из резервной копии" : "При сохранении", fonts().small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(r.right() - 96, r.y + 25, 84, 18), z, fonts().small, t.textDim, AL_RIGHT | AL_VCENTER);
    }
    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fill(Rect(0, 0, clientW(), clientH()), t.window);
        p.textIn(Rect(18, 14, clientW() - 36, 32), baseOf(path), F.title, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        Rect a = area();
        p.fillRound(a, RADIUS_S, t.card);
        p.strokeRound(a, RADIUS_S, 1.5f, withAlpha(t.text, 60));
        const char* say = waiting ? "Достаю из резервной копии..." : hint;
        if (*say) p.textIn(a.inset(16), say, F.body, t.textDim, AL_CENTER | AL_VCENTER);
        else if (pic.px) {
            int w = imin(pic.w, a.w - 24), h = (int)((i64)pic.h * w / pic.w);
            if (h > a.h - 24) { h = a.h - 24; w = (int)((i64)pic.w * h / pic.h); }
            if (w > 0 && h > 0) p.blitScaled(pic, Rect(a.x + (a.w - w) / 2, a.y + (a.h - h) / 2, w, h));
        } else if (text) paintText(p, a);
    }
    void paintText(Painter& p, Rect a) {
        const Theme& t = theme();
        Painter::State was = p.save();
        p.clipRect(a.inset(4));
        int y = a.y + 8 - bar.pos;
        for (u64 k = 0; k <= textLen && y < a.bottom(); y += LINE_H) {
            u64 e = k;
            while (e < textLen && text[e] != '\n') ++e;
            if (y > a.y - LINE_H && e > k) {
                char line[400];
                u64 l = e - k < sizeof(line) - 1 ? e - k : sizeof(line) - 1;
                while (l && k + l < e && (text[k + l] & 0xC0) == 0x80) --l;
                memcpy(line, text + k, l);
                line[l] = 0;
                for (char* s = line; *s; ++s) if (*s == '\t' || *s == '\r') *s = ' ';
                p.textIn(Rect(a.x + 12, y, a.w - 32, LINE_H), line, fonts().mono, t.text, AL_LEFT | AL_VCENTER);
            }
            k = e + 1;
        }
        p.restore(was);
        if (bar.needed()) bar.paint(p);
    }
    void onMouseContent(const MouseEvent& e) override {
        if (!text || !bar.needed()) return;
        if (e.type == MOUSE_WHEEL && area().contains(e.x, e.y)) { bar.pos -= e.wheel * LINE_H * 3; bar.clamp(); invalidate(); return; }
        if (bar.mouse(e)) invalidate();
    }
};
}

Window* launchVersions(const char* path) {
    if (!path || !*path) return nullptr;
    VersionsWin* w = new VersionsWin(path);
    w->setIcon("app-backup");
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}
}
