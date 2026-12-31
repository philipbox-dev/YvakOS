// ЫвакОС - "Пароли": записи под одним главным паролем, коды TOTP, новые пароли, ввоз из CSV.
#include "applist.hpp"
#include "fileutil.hpp"
#include "sealed_file.hpp"
#include "vault_data.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/rtc.hpp"
#include "../lib/string.h"
#include "../net/tls.hpp"
#include "../ui/dialogs.hpp"

namespace yvak::desk {
namespace {
using namespace yvak::ui;
using vault::Entry;

constexpr const char* FILE_NAME = "сейф";
constexpr int LIST_W = 300, ROW = 62, LABEL_H = 20;
constexpr u64 LOCK_MS = 5 * 60 * 1000, SAVE_MS = 700, CLIP_MS = 30 * 1000;
constexpr int MIN_MASTER = 8, TICK = 250;

class VaultWin;
VaultWin* g_win = nullptr;

u32 lower(u32 c) { return (c >= 'A' && c <= 'Z') || (c >= 0x410 && c <= 0x42F) ? c + 32 : c == 0x401 ? 0x451 : c; }
bool contains(const char* s, const char* what) {
    int n = (int)strlen(s), m = (int)strlen(what);
    if (!m) return true;
    for (int i = 0; i < n;) {
        int a = i, b = 0;
        u32 x = 0, y = 0;
        while (b < m && a < n) { int k = utf8Decode(s + a, n - a, x), l = utf8Decode(what + b, m - b, y); if (lower(x) != lower(y)) break; a += k; b += l; }
        if (b >= m) return true;
        i += utf8Decode(s + i, n - i, x);
    }
    return false;
}

class VaultWin : public Form {
public:
    // Закрыто
    TextField *fPass, *fAgain;
    Button* bOpen;
    char trouble[160] = "";
    bool fresh = false;
    // Открыто
    TextField *search, *f[vault::FIELDS];
    ListView* list;
    Button *bNew, *bMore, *bShow, *bGen, *bCopy[3], *bDel;
    SealKey key;
    Entry* e = nullptr;
    int n = 0, view[vault::MAX], nv = 0, cur = -1;
    bool filling = false;
    u64 dirtyAt = 0, copiedAt = 0;
    char copied[160] = "";

    VaultWin() : Form("Пароли", 900, 600) {
        g_win = this;
        placeKey = "Пароли";
        minW = 780; minH = 560;
        VaultWin* self = this;
        fPass = add(new TextField("Главный пароль"));
        fAgain = add(new TextField("Ещё раз"));
        fPass->password = fAgain->password = true;
        fPass->onEnter = [self]() { if (self->fresh) self->setFocus(self->fAgain); else self->unlock(); };
        fAgain->onEnter = [self]() { self->unlock(); };
        bOpen = add(new Button("Открыть", BTN_PRIMARY, "key-round"));
        bOpen->onClick = [self]() { self->unlock(); };

        search = add(new TextField("Поиск"));
        search->onChange = [self]() { self->filter(); };
        list = add(new ListView());
        list->rowH = 52;
        copyIcon(list->emptyIcon, "key-round", 32);
        copyIcon(list->emptyText, "Записей нет", 96);
        list->count = [self]() { return self->nv; };
        list->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->row(p, i, r, sel, hov); };
        list->onSelect = [self](int i) { if (i >= 0 && i < self->nv) self->show(self->view[i]); };
        bNew = add(new Button("Новая запись", BTN_PRIMARY, "plus"));
        bNew->onClick = [self]() { self->create(); };
        bMore = add(new Button("", BTN_SECONDARY, "ellipsis"));
        bMore->onClick = [self]() { self->more(); };
        static const char* const HINTS[] = { "Название", "https://", "Почта или имя", "Пароль", "Секрет из настроек сайта", "Что угодно" };
        for (int i = 0; i < vault::FIELDS; ++i) {
            f[i] = add(new TextField(HINTS[i]));
            f[i]->onChange = [self, i]() { self->edited(i); };
        }
        bShow = add(new Button("", BTN_SECONDARY, "eye"));
        bShow->onClick = [self]() { self->f[3]->password = !self->f[3]->password; self->invalidate(); };
        bGen = add(new Button("Придумать", BTN_SECONDARY, "sparkles"));
        bGen->onClick = [self]() { self->generate(); };
        for (int i = 0; i < 3; ++i) {
            bCopy[i] = add(new Button("", BTN_SECONDARY, "copy"));
            bCopy[i]->onClick = [self, i]() { self->copyField(i); };
        }
        bDel = add(new Button("Удалить", BTN_DANGER, "trash-2"));
        bDel->onClick = [self]() { self->drop(); };
        lock();
        setTimer(TICK);
    }
    ~VaultWin() override { close_(); clearClip(); if (g_win == this) g_win = nullptr; }

    static void copyIcon(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
    bool opened() const { return e; }

    // ---- замок ----
    void close_() {
        if (dirtyAt) save();
        if (e) freeSecret(e, sizeof(Entry) * vault::MAX);
        e = nullptr; n = nv = 0; cur = -1;
        key.forget();
        for (TextField* t : f) hide(t);
        hide(fPass); hide(fAgain);
    }
    void hide(TextField* t) { filling = true; sealed::wipe(t->buf, sizeof(t->buf)); t->setText(""); filling = false; }
    void lock() {
        close_();
        fresh = !sealExists(appDataDir("пароли"), FILE_NAME);
        trouble[0] = 0;
        bOpen->setText(fresh ? "Создать" : "Открыть");
        sync();
        setFocus(fPass);
    }
    void unlock() {
        const char* why = nullptr;
        u8* raw = nullptr;
        u64 len = 0;
        if (fresh) {
            if (utf8Count(fPass->value()) < MIN_MASTER) why = "Нужно хотя бы 8 знаков. Хорошо подходит фраза из нескольких слов.";
            else if (strcmp(fPass->value(), fAgain->value())) why = "Пароли не совпали.";
            else if (!sealNew(fPass->value(), key)) why = "Не хватило памяти.";
        } else switch (sealLoad(appDataDir("пароли"), FILE_NAME, fPass->value(), key, raw, len)) {
            case SEAL_OK: break;
            case SEAL_WRONG: why = "Пароль не подходит."; break;
            case SEAL_NOMEM: why = "Не хватило памяти."; break;
            default: why = "Файл с паролями повреждён."; break;
        }
        if (!why && !(e = static_cast<Entry*>(allocBytes(sizeof(Entry) * vault::MAX)))) why = "Не хватило памяти.";
        if (why) { freeSecret(raw, len); copyIcon(trouble, why, sizeof(trouble)); fPass->selectAll(); setFocus(fPass); invalidate(); return; }
        n = raw ? vault::parse(reinterpret_cast<const char*>(raw), len, e, vault::MAX) : 0;
        freeSecret(raw, len);
        if (fresh) save();
        fresh = false;
        hide(fPass); hide(fAgain);
        search->setText("");
        filter();
        cur = -1;
        if (nv) { list->select(0, false); show(view[0]); } else show(-1);
        setFocus(search);
    }
    static int utf8Count(const char* s) { int k = 0; for (; *s; ++s) if (((u8)*s & 0xC0) != 0x80) ++k; return k; }

    void save() {
        dirtyAt = 0;
        u64 cap = sealed::HEAD + sizeof(Entry) * (u64)(n + 1);
        u8* b = static_cast<u8*>(allocBytes(cap));
        bool ok = false;
        if (b) {
            u64 len = vault::render(e, n, reinterpret_cast<char*>(b) + sealed::HEAD);
            ok = sealSave(appDataDir("пароли"), FILE_NAME, b, len, key);
            freeSecret(b, cap);
        }
        if (!ok) notify("Пароли", "Не записалось. Проверьте место на диске.", "key-round", N_ERROR);
    }
    void dirty() { dirtyAt = wm::nowMs(); }

    void onTimer() override {
        Form::onTimer();
        if (copiedAt && wm::nowMs() - copiedAt > CLIP_MS) clearClip();
        if (!opened()) return;
        if (dirtyAt && wm::nowMs() - dirtyAt > SAVE_MS) save();
        if (locked() || wm::idleMs() > LOCK_MS) { lock(); return; }
        if (cur >= 0 && e[cur].totp[0]) invalidate();
    }

    // ---- записи ----
    void filter() {
        if (!e) return;
        nv = 0;
        for (int i = 0; i < n; ++i)
            if (contains(e[i].title, search->value()) || contains(e[i].site, search->value()) || contains(e[i].login, search->value())) view[nv++] = i;
        for (int i = 1; i < nv; ++i)
            for (int j = i; j > 0 && strcmp(e[view[j]].title, e[view[j - 1]].title) < 0; --j) { int t = view[j]; view[j] = view[j - 1]; view[j - 1] = t; }
        int at = -1;
        for (int i = 0; i < nv; ++i) if (view[i] == cur) at = i;
        list->select(at, false);
        list->invalidate();
        invalidate();
    }
    void show(int i) {
        cur = i;
        filling = true;
        for (int k = 0; k < vault::FIELDS; ++k) f[k]->setText(i >= 0 ? vault::field(e[i], k).p : "");
        f[3]->password = true;
        filling = false;
        sync();
    }
    void edited(int k) {
        if (filling || cur < 0) return;
        vault::put(vault::field(e[cur], k), f[k]->value(), f[k]->length());
        dirty();
        if (k == 0) filter();
        invalidate();
    }
    void create() {
        if (n == vault::MAX) return;
        e[n] = Entry();
        char title[] = "Новая запись";
        vault::put(vault::field(e[n], 0), title, (int)strlen(title));
        cur = n++;
        search->setText("");
        filter();
        for (int i = 0; i < nv; ++i) if (view[i] == cur) { list->select(i, false); list->ensureVisible(i); }
        show(cur);
        setFocus(f[0]);
        f[0]->selectAll();
        dirty();
    }
    void drop() {
        if (cur < 0) return;
        VaultWin* self = this;
        messageBox(this, "Удалить запись?", e[cur].title, "Удалить|Отмена", DLG_QUESTION, [self](int b) {
            if (b != 0 || self->cur < 0 || !self->e) return;
            for (int i = self->cur + 1; i < self->n; ++i) self->e[i - 1] = self->e[i];
            sealed::wipe(&self->e[--self->n], sizeof(Entry));
            self->show(-1);
            self->filter();
            self->dirty();
        });
    }
    void generate() {
        if (cur < 0) return;
        char p[24];
        vault::generate(p, 20, true, net::tls::randomBytes);
        f[3]->password = false;
        f[3]->setText(p);
        edited(3);
        sealed::wipe(p, sizeof(p));
    }
    void copyField(int i) {
        if (cur < 0) return;
        if (i == 0) { clipboard::set(e[cur].login, (int)strlen(e[cur].login)); return; }
        char code[8] = "";
        if (i == 2) { int c = vault::totp(e[cur].totp, rtc::epoch()); if (c < 0) return; for (int k = 5; k >= 0; --k, c /= 10) code[k] = (char)('0' + c % 10); }
        copyIcon(copied, i == 1 ? e[cur].pass : code, sizeof(copied));
        clipboard::setSecret(copied, (int)strlen(copied));
        copiedAt = wm::nowMs();
        invalidate();
    }
    // Если после пароля скопировали что-то своё, оно остаётся.
    void clearClip() {
        if (copiedAt && !strcmp(clipboard::get(), copied)) clipboard::setSecret("", 0);
        sealed::wipe(copied, sizeof(copied));
        copiedAt = 0;
        invalidate();
    }
    void import(const char* path) {
        fs::Node* file = fs::resolve(path, nullptr);
        int len = 0;
        char* s = file && fs::sizeOf(file) < 16 * 1024 * 1024 ? readAll(file, &len) : nullptr;
        int k = s && e ? vault::fromCsv(s, (u64)len, e + n, vault::MAX - n) : -1;
        freeSecret(s, (u64)len);
        if (k < 0) { messageBox(this, "Не получилось", "Это не CSV с паролями. Его делают Chrome, Firefox, Яндекс Браузер, Bitwarden и другие: в настройках паролей пункт \"Экспорт\".", "Понятно", DLG_WARN, nullptr); return; }
        n += k;
        filter();
        dirty();
        messageBox(this, "Записи добавлены", "В файле CSV пароли лежат открыто. Удалите его, когда проверите, что всё на месте.", "Понятно", DLG_INFO, nullptr);
    }
    void more() {
        VaultWin* self = this;
        MenuItem m[] = {
            { "Ввезти из CSV…", "download", nullptr, 1, false, false },
            { "Сменить главный пароль…", "key-round", nullptr, 2, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Закрыть на замок", "lock", "Ctrl+L", 3, false, false },
        };
        Point sp = toScreen(bMore->r.x, bMore->r.bottom() + 4);
        showMenu(this, sp.x, sp.y, m, 4, [self](int id) {
            if (id == 1) fileDialog(self, FD_OPEN, "Файл CSV с паролями", nullptr, nullptr, [self](const char* p) { if (p && p[0] && self->e) self->import(p); });
            else if (id == 2) self->rekey();
            else if (id == 3) self->lock();
        });
    }
    void rekey();
    bool onKey(const KeyEvent& k) override {
        if (k.down && opened() && (k.mods & keyboard::M_CTRL) && k.key == 'l') { lock(); return true; }
        if (k.down && opened() && (k.mods & keyboard::M_CTRL) && k.key == 'n') { create(); return true; }
        return Form::onKey(k);
    }

    // ---- вид ----
    void sync() {
        bool on = opened(), rec = on && cur >= 0;
        fPass->visible = bOpen->visible = !on;
        fAgain->visible = !on && fresh;
        search->visible = list->visible = bNew->visible = bMore->visible = on;
        for (TextField* t : f) t->visible = rec;
        for (Button* b : bCopy) b->visible = rec;
        bShow->visible = bGen->visible = bDel->visible = rec;
        layout();
        invalidate();
    }
    int fieldY(int i) const { return 28 + i * ROW + LABEL_H; }
    void layout() override {
        int W = clientW(), H = clientH(), cx = W / 2 - 160, y = H / 2 - 10;
        fPass->setRect(Rect(cx, y, 320, 40));
        fAgain->setRect(Rect(cx, y + 50, 320, 40));
        bOpen->setRect(Rect(cx, y + (fresh ? 104 : 54), 320, 40));
        search->setRect(Rect(12, 12, LIST_W - 24, 36));
        list->setRect(Rect(6, 56, LIST_W - 12, H - 56 - 60));
        bNew->setRect(Rect(12, H - 50, LIST_W - 24 - 46, 38));
        bMore->setRect(Rect(LIST_W - 12 - 38, H - 50, 38, 38));
        int x = LIST_W + 24, w = W - x - 24;
        const int tail[] = { 0, 0, 46, 46 * 2 + 138, 46 + 130, 0 };
        for (int i = 0; i < vault::FIELDS; ++i) f[i]->setRect(Rect(x, fieldY(i), w - tail[i], 38));
        bCopy[0]->setRect(Rect(x + w - 38, fieldY(2), 38, 38));
        bGen->setRect(Rect(x + w - 130, fieldY(3), 130, 38));
        bShow->setRect(Rect(x + w - 130 - 46, fieldY(3), 38, 38));
        bCopy[1]->setRect(Rect(x + w - 130 - 92, fieldY(3), 38, 38));
        bCopy[2]->setRect(Rect(x + w - 38, fieldY(4), 38, 38));
        bDel->setRect(Rect(x + w - 130, H - 50, 130, 38));
    }
    void row(Painter& p, int i, Rect r, bool sel, bool hov) {
        if (!e || i >= nv) return;
        const Theme& t = theme();
        const Entry& it = e[view[i]];
        if (sel || hov) p.fillRound(r.inset(2), 6, sel ? t.accentSoft : t.hover);
        p.icon("key-round", 18, r.x + 12, r.y + 17, sel ? t.accent : t.textDim);
        p.textIn(Rect(r.x + 40, r.y + 6, r.w - 52, 20), it.title, fonts().bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(r.x + 40, r.y + 27, r.w - 52, 18), it.login[0] ? it.login : it.site, fonts().small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int W = clientW(), H = clientH();
        p.fill(Rect(0, 0, W, H), t.window);
        if (!opened()) {
            p.iconCentered("lock", 56, Rect(0, H / 2 - 170, W, 64), t.accent);
            p.textIn(Rect(0, H / 2 - 96, W, 30), fresh ? "Придумайте главный пароль" : "Пароли под замком", F.sub, t.text, AL_CENTER | AL_VCENTER);
            p.textIn(Rect(0, H / 2 - 62, W, 24), fresh ? "Он открывает все остальные. Восстановить его нельзя, запомните." : "Введите главный пароль.", F.body, t.textDim, AL_CENTER | AL_VCENTER);
            if (trouble[0]) p.textIn(Rect(0, bOpen->r.bottom() + 14, W, 24), trouble, F.body, t.danger, AL_CENTER | AL_VCENTER);
            return;
        }
        p.fill(Rect(0, 0, LIST_W, H), t.sidebar);
        p.fill(Rect(LIST_W, 0, t.borderPx, H), t.ink);
        int x = LIST_W + 24;
        if (cur < 0) {
            p.iconCentered("key-round", 44, Rect(LIST_W, H / 2 - 70, W - LIST_W, 50), t.textFaint);
            p.textIn(Rect(LIST_W, H / 2, W - LIST_W, 24), n ? "Выберите запись слева" : "Добавьте первую запись или ввезите пароли из браузера", F.body, t.textDim, AL_CENTER | AL_VCENTER);
            return;
        }
        static const char* const NAMES[] = { "Название", "Сайт", "Имя", "Пароль", "Код из приложения (TOTP)", "Заметка" };
        for (int i = 0; i < vault::FIELDS; ++i) p.textIn(Rect(x, fieldY(i) - LABEL_H, 300, 18), NAMES[i], F.small, t.textDim, AL_LEFT | AL_VCENTER);
        if (e[cur].totp[0]) {
            u64 now = rtc::epoch();
            int c = vault::totp(e[cur].totp, now), left = 30 - (int)(now % 30);
            Rect r(bCopy[2]->r.x - 130, bCopy[2]->r.y, 122, 38);
            if (c < 0) p.textIn(r, "секрет неверный", F.small, t.danger, AL_RIGHT | AL_VCENTER);
            else {
                char s[8];
                for (int k = 6; k >= 0; --k) { if (k == 3) { s[k] = ' '; continue; } s[k] = (char)('0' + c % 10); c /= 10; }
                s[7] = 0;
                p.textIn(Rect(r.x, r.y, r.w, 30), s, F.sub, t.text, AL_RIGHT | AL_VCENTER);
                p.fill(Rect(r.right() - left * 3, r.bottom() - 5, left * 3, 3), left > 5 ? t.accent : t.danger);
            }
        }
        if (copiedAt) p.textIn(Rect(x, H - 50, W - x - 170, 38), "Скопировано. Через полминуты сотру из буфера.", F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
};

class RekeyDlg : public Form {
public:
    TextField *a, *b;
    Button* ok;
    const char* why = "";
    RekeyDlg() : Form("Новый главный пароль", 400, 230) {
        flags &= ~(u32)WF_RESIZE;
        RekeyDlg* self = this;
        a = add(new TextField("Новый пароль"));
        b = add(new TextField("Ещё раз"));
        a->password = b->password = true;
        a->setRect(Rect(24, 20, 352, 38));
        b->setRect(Rect(24, 68, 352, 38));
        ok = add(new Button("Сменить", BTN_PRIMARY));
        ok->setRect(Rect(236, 160, 140, 38));
        ok->onClick = [self]() { self->done(); };
        a->onEnter = [self]() { self->setFocus(self->b); };
        b->onEnter = [self]() { self->done(); };
        setFocus(a);
    }
    ~RekeyDlg() override { sealed::wipe(a->buf, sizeof(a->buf)); sealed::wipe(b->buf, sizeof(b->buf)); }
    void done() {
        VaultWin* w = g_win;
        if (!w || !w->opened()) { close(); return; }
        SealKey k;
        if (VaultWin::utf8Count(a->value()) < MIN_MASTER) why = "Нужно хотя бы 8 знаков.";
        else if (strcmp(a->value(), b->value())) why = "Пароли не совпали.";
        else if (!sealNew(a->value(), k)) why = "Не хватило памяти.";
        else { w->key = k; w->save(); k.forget(); close(); return; }
        invalidate();
    }
    void paintContent(Painter& p) override {
        p.fill(Rect(0, 0, clientW(), clientH()), theme().window);
        p.textIn(Rect(24, 116, 352, 24), why, fonts().small, theme().danger, AL_LEFT | AL_VCENTER);
    }
};
void VaultWin::rekey() {
    RekeyDlg* d = new RekeyDlg();
    d->centerOn(this);
    wm::add(d, true);
}
}

Window* launchVault(const char*) {
    VaultWin* w = new VaultWin();
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}
}
