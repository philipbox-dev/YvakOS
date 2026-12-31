// ЫвакОС - окно сейфа: ввод пароля, новый сейф, папка под пароль (работа в safe.cpp).
#include "safe.hpp"
#include "sealed_file.hpp"
#include "fileutil.hpp"
#include "../lib/string.h"
#include "../ui/dialogs.hpp"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

constexpr int MIN_PASS = 8, POLL_MS = 100;
constexpr const char* NEW = "новый:";

int letters(const char* s) { int n = 0; for (; *s; ++s) if ((*s & 0xC0) != 0x80) ++n; return n; }

class SafeDlg : public Form {
public:
    SafeOp op;
    char path[512] = {};
    TextField *name = nullptr, *pass, *again = nullptr;
    Button* ok;
    bool waiting = false;
    const char* why = "";
    int textY = 0;

    SafeDlg(SafeOp o, const char* p) : Form(o == SAFE_OPEN ? "Открыть сейф" : o == SAFE_NEW ? "Новый сейф" : "Закрыть папку паролем", 440, 100, WF_DIALOG) {
        op = o;
        flags &= ~(u32)WF_RESIZE;
        scopy(path, p, sizeof(path));
        SafeDlg* self = this;
        int y = op == SAFE_OPEN ? 56 : 20;
        auto field = [&](const char* hint, bool secret) {
            TextField* t = add(new TextField(hint));
            t->password = secret;
            t->setRect(Rect(24, y, 392, 38));
            y += 48;
            return t;
        };
        if (op == SAFE_NEW) { name = field("Имя сейфа", false); name->setText("Сейф"); }
        pass = field("Пароль", true);
        if (op != SAFE_OPEN) again = field("Ещё раз", true);
        textY = y;
        y += op == SAFE_OPEN ? 32 : 92;
        ok = add(new Button(op == SAFE_OPEN ? "Открыть" : op == SAFE_NEW ? "Создать" : "Закрыть папку", BTN_PRIMARY));
        ok->setRect(Rect(256, y, 160, 38));
        ok->onClick = [self]() { self->start(); };
        if (name) name->onEnter = [self]() { self->setFocus(self->pass); };
        pass->onEnter = [self]() { if (self->again) self->setFocus(self->again); else self->start(); };
        if (again) again->onEnter = [self]() { self->start(); };
        setClientSize(440, y + 58);
        setFocus(name ? name : pass);
        if (name) name->selectAll();
    }
    ~SafeDlg() override { hide(pass); if (again) hide(again); }
    static void hide(TextField* t) { sealed::wipe(t->buf, sizeof(t->buf)); t->setText(""); }

    void start() {
        if (waiting) return;
        why = "";
        char to[512];
        scopy(to, path, sizeof(to));
        if (op != SAFE_OPEN) {
            if (letters(pass->value()) < MIN_PASS) why = "Нужно хотя бы 8 знаков.";
            else if (strcmp(pass->value(), again->value())) why = "Пароли не совпали.";
        }
        if (name && !*why) {
            char full[256];
            scopy(full, name->value(), sizeof(full));
            int l = (int)strlen(full);
            scopy(full + l, SAFE_EXT, (int)sizeof(full) - l);
            if (!l || !fs::validName(full)) why = "Такое имя не подойдёт.";
            l = (int)strlen(to);
            if (l && to[l - 1] != '/') to[l++] = '/';
            scopy(to + l, full, (int)sizeof(to) - l);
        }
        if (!*why && !safeStart(op, to, pass->value())) why = "Сейчас занят другой сейф, попробуйте ещё раз.";
        if (!*why) { waiting = true; ok->enabled = false; setTimer(POLL_MS); }
        invalidate();
    }
    void onTimer() override {
        Form::onTimer();
        if (!waiting) return;
        SafeState s = safeState();
        if (s.busy) { setTimer(POLL_MS); return; }
        waiting = false;
        ok->enabled = true;
        if (!s.ok) {
            why = s.why;
            if (op == SAFE_OPEN) { hide(pass); setFocus(pass); }
            invalidate();
            return;
        }
        if (op == SAFE_PACK) notify("Папка закрыта паролем", "Она стала файлом .сейф. Откройте его, чтобы работать с файлами.", "lock-keyhole", N_OK);
        else launch("files", s.root);
        destroy();
    }
    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fill(Rect(0, 0, clientW(), clientH()), t.window);
        if (op == SAFE_OPEN) {
            const char* b = path;
            for (const char* s = path; *s; ++s) if (*s == '/') b = s + 1;
            p.textIn(Rect(24, 16, 392, 28), b, F.title, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }
        int y = textY;
        if (op != SAFE_OPEN) {
            p.textIn(Rect(24, y, 392, 20), "Забытый пароль восстановить нельзя, и файлы вместе с ним.", F.small, t.textDim, AL_LEFT | AL_VCENTER);
            p.textIn(Rect(24, y + 22, 392, 20), op == SAFE_NEW ? "В сейф помещается до 128 МБ." : "Открытые файлы сотрутся с диска, останется один шифр.", F.small, t.textDim, AL_LEFT | AL_VCENTER);
            y += 54;
        }
        if (waiting) p.textIn(Rect(24, y, 392, 24), op == SAFE_OPEN ? "Открываю..." : "Шифрую...", F.small, t.textDim, AL_LEFT | AL_VCENTER);
        else p.textIn(Rect(24, y, 392, 24), why, F.small, t.danger, AL_LEFT | AL_VCENTER);
    }
};
}

Window* launchSafe(const char* arg) {
    if (!arg || !*arg) return nullptr;
    SafeOp op = SAFE_OPEN;
    if (!strncmp(arg, NEW, strlen(NEW))) { op = SAFE_NEW; arg += strlen(NEW); }
    else if (fs::Node* n = fs::lookup(arg, nullptr)) if (n->isDir) op = SAFE_PACK;
    SafeDlg* d = new SafeDlg(op, arg);
    d->centerOn(nullptr);
    wm::add(d, true);
    return d;
}
}
