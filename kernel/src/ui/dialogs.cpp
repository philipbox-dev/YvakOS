#include "../ui/locale.hpp"
// ЫвакОС - стандартные диалоги.
#include "dialogs.hpp"
#include "../drivers/keyboard.hpp"
#include "../lib/string.h"

namespace yvak::ui {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

class MsgBox : public Form {
public:
    char text[1200];
    int icon;
    Button* btns[4];
    int nb = 0;
    Fn<void(int)> cb;
    int textH = 0;

    MsgBox(const char* title, const char* t, const char* buttons, int ic) : Form(title, 460, 200, WF_DIALOG) {
        scopy(text, locale::tr(t), sizeof(text));
        icon = ic;
        char lab[4][40]; int n = 0, k = 0;
        for (const char* p = locale::tr(buttons); ; ++p) {
            if (*p == '|' || !*p) { lab[n][k] = 0; if (n < 3) ++n; k = 0; if (!*p) break; }
            else if (k < 39) lab[n][k++] = *p;
        }
        nb = n;
        // Длинные подписи раздвигают окно, иначе кнопки уходят за левый край.
        int bw[4], width = 48 - 12;
        for (int i = 0; i < n; ++i) { bw[i] = imax(110, textWidth(fonts().bold, lab[i]) + 36); width += bw[i] + 12; }
        width = imax(460, width);
        textH = measureWrap(width - 112, text, fonts().body, 22);
        int h = imax(60, textH) + 40 + 76;
        setClientSize(width, h);
        int x = width - 24;
        for (int i = n - 1; i >= 0; --i) {
            int w = bw[i];
            x -= w;
            btns[i] = add(new Button(lab[i], i == 0 ? BTN_PRIMARY : BTN_SECONDARY));
            btns[i]->r = Rect(x, h - 24 - 42, w, 42);
            MsgBox* self = this;
            int idx = i;
            btns[i]->onClick = [self, idx]() { self->finish(idx); };
            x -= 12;
        }
        setFocus(btns[0]);
    }
    void finish(int i) {
        Fn<void(int)> c = cb;
        destroy();
        if (c) c(i);
    }
    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const char* ic = icon == DLG_WARN ? "flag" : icon == DLG_ERROR ? "x" : icon == DLG_QUESTION ? "message-square" : "info";
        Color bg = icon == DLG_WARN ? t.warning : icon == DLG_ERROR ? t.danger : icon == DLG_QUESTION ? t.info : t.accent;
        Rect ir(24, 26, 44, 44);
        p.fillRound(ir.offset(3, 3), 8, t.hardShadow);
        p.fillRound(ir, 8, bg);
        p.strokeRound(ir, 8, 2, t.ink);
        p.iconCentered(ic, 22, ir, rgb(0xFFFFFF));
        p.textWrap(Rect(88, 30, clientW() - 112, textH + 10), text, fonts().body, t.text, 22);
        p.fill(Rect(0, clientH() - 90, clientW(), 2), withAlpha(t.ink, 40));
    }
    void onAccept() override { finish(0); }
    void onEscape() override { finish(nb - 1); }
    bool onCloseRequest() override {
        Fn<void(int)> c = cb;
        cb = nullptr;
        if (c) c(nb - 1);
        return true;
    }
};

class InBox : public Form {
public:
    char prompt[200];
    TextField* field;
    Fn<void(const char*)> ok;
    InBox(const char* title, const char* pr, const char* init, const char* okText) : Form(title, 460, 196, WF_DIALOG) {
        scopy(prompt, locale::tr(pr), sizeof(prompt));
        field = add(new TextField(""));
        field->setText(init);
        field->r = Rect(24, 56, 412, 44);
        Button* b1 = add(new Button(okText, BTN_PRIMARY));
        Button* b2 = add(new Button("Отмена", BTN_SECONDARY));
        b1->r = Rect(460 - 24 - 120, 196 - 24 - 42, 120, 42);
        b2->r = Rect(460 - 24 - 120 - 12 - 120, 196 - 24 - 42, 120, 42);
        InBox* self = this;
        b1->onClick = [self]() { self->accept(); };
        b2->onClick = [self]() { self->destroy(); };
        field->onEnter = [self]() { self->accept(); };
        setFocus(field);

        field->selectAll();
    }
    void accept() {
        char v[512]; scopy(v, field->value(), sizeof(v));
        Fn<void(const char*)> c = ok;
        destroy();
        if (c) c(v);
    }
    void paintContent(Painter& p) override { p.text(24, 20, prompt, fonts().bold, theme().text); }
    void onEscape() override { destroy(); }
};
}

void messageBox(Window* owner, const char* title, const char* text, const char* buttons, int icon, Fn<void(int)> onResult) {
    MsgBox* m = new MsgBox(title, text, buttons && buttons[0] ? buttons : "ОК", icon);
    m->cb = onResult;
    m->owner = owner;
    m->centerOn(owner);
    wm::add(m, true);
}

void inputBox(Window* owner, const char* title, const char* prompt, const char* initial, Fn<void(const char*)> onOk, const char* okText) {
    InBox* b = new InBox(title, prompt, initial, okText);
    b->ok = onOk;
    b->owner = owner;
    b->centerOn(owner);
    wm::add(b, true);
}
}
