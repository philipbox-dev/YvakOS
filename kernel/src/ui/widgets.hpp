// ЫвакОС - виджеты: кнопки, поля ввода, переключатели, списки, меню.

#pragma once
#include "wm.hpp"
#include "theme.hpp"

namespace yvak::ui {
class Form;

class Widget {
public:
    virtual ~Widget() {}
    virtual void paint(Painter& p) { (void)p; }
    virtual void onMouse(const MouseEvent& e) { (void)e; }
    virtual bool onKey(const KeyEvent& e) { (void)e; return false; }
    virtual void onFocus(bool f) { (void)f; }
    virtual int  cursor(int x, int y) { (void)x; (void)y; return CUR_ARROW; }
    virtual void onTick() {}
    virtual void setRect(Rect nr) { r = nr; invalidate(); }
    virtual bool isButton() const { return false; }
    virtual bool passWheel() const { return false; }     // колесо отдать странице

    void invalidate();
    bool focused() const;
    void focus();

    Rect r;
    Form* form = nullptr;
    bool visible = true, enabled = true, focusable = false;
    bool hovered = false, pressed = false;
    int tag = 0;
    int clipTop = 0;             // выше этой строки не рисуется и не нажимается: прокрутка под заголовок
};

class Form : public Window {
public:
    Form(const char* title, int w, int h, u32 flags = WF_NORMAL);
    ~Form() override;

    template <typename T> T* add(T* w) { addWidget(w); return w; }
    void addWidget(Widget* w);
    void removeWidget(Widget* w);
    void setFocus(Widget* w);
    Widget* focusWidget() const { return focus_; }
    void focusNext(bool back);
    bool focusButton(bool back);

    virtual void paintContent(Painter& p) { (void)p; }

    virtual void onMouseContent(const MouseEvent& e) { (void)e; }

    virtual bool onKeyContent(const KeyEvent& e) { (void)e; return false; }
    virtual void layout() {}

    virtual void onAccept() {}
    virtual void onEscape() {}

    void validate();
    void paint(Painter& p) override;
    void onMouse(const MouseEvent& e) override;
    bool onKey(const KeyEvent& e) override;
    void onResize() override { layout(); invalidate(); }
    void onFocus(bool f) override;
    void onTimer() override;
    int cursorAt(int x, int y) override;

    // Настройки со всеми страницами давно перевалили за 160: последняя страница (сенсор)
    // молча не влезала. Запас с головой.
    Widget* widgets_[512];
    int nw_ = 0;
protected:
    Widget* focus_ = nullptr;
    Widget* hover_ = nullptr;
    Widget* capture_ = nullptr;
    u64 lastTick_ = 0;
};

class Label : public Widget {
public:
    Label(const char* text, const Face* f = nullptr, int align = AL_LEFT | AL_VCENTER);
    void setText(const char* t);
    void validate();
    void paint(Painter& p) override;
    char text[256];
    const Face* font;
    int align;
    int role = 0;
    bool wrap = false;
};

enum ButtonKind { BTN_PRIMARY, BTN_SECONDARY, BTN_GHOST, BTN_DANGER, BTN_ICON };

class Button : public Widget {
public:
    Button(const char* text, ButtonKind kind = BTN_SECONDARY, const char* icon = nullptr);
    void validate();
    void paint(Painter& p) override;
    void onMouse(const MouseEvent& e) override;
    bool onKey(const KeyEvent& e) override;
    int cursor(int, int) override { return CUR_ARROW; }
    bool isButton() const override { return true; }
    void setText(const char* t);
    char text[64];
    char icon[32];
    ButtonKind kind;
    bool checked = false;
    int iconSize = 16;
    const Face* font = nullptr;
    int align = AL_CENTER;
    Color customBg = 0;
    Color customFg = 0;
    Fn<void()> onClick;
};

class TextField : public Widget {
public:
    explicit TextField(const char* placeholder = "");
    void validate();
    void paint(Painter& p) override;
    void onMouse(const MouseEvent& e) override;
    bool onKey(const KeyEvent& e) override;
    void onFocus(bool f) override;
    void onTick() override;
    int cursor(int, int) override { return CUR_TEXT; }

    void setText(const char* t);
    const char* value() const { return buf; }
    int length() const { return len; }
    void selectAll();
    void selectStem();          // имя файла без расширения

    char buf[512];
    int len = 0;
    char placeholder[96];
    char icon[32];
    bool password = false;
    bool readOnly = false;
    const Face* font = nullptr;
    Fn<void()> onChange;
    Fn<void()> onEnter;
    Fn<bool(const KeyEvent&)> onKeyHook;

private:
    int caret_ = 0, anchor_ = 0, scroll_ = 0;
    bool blink_ = true, dragging_ = false;
    void insert(const char* s, int n);
    void eraseSel();
    bool hasSel() const { return caret_ != anchor_; }
    int textX() const;
    void ensureVisible();
    void changed();
};

class CheckBox : public Widget {
public:
    explicit CheckBox(const char* text, bool on = false);
    void validate();
    void paint(Painter& p) override;
    void onMouse(const MouseEvent& e) override;
    bool onKey(const KeyEvent& e) override;
    char text[96];
    bool on;
    Fn<void()> onChange;
};

class Switch : public Widget {
public:
    explicit Switch(bool on = false);
    void validate();
    void paint(Painter& p) override;
    void onMouse(const MouseEvent& e) override;
    bool onKey(const KeyEvent& e) override;
    bool on;
    Fn<void()> onChange;
};

class Slider : public Widget {
public:
    bool passWheel() const override { return !wheelAlways && !focused(); }
    bool wheelAlways = true;      // false: на прокручиваемой странице колесо листает её, пока по ползунку не щёлкнули
    Slider(int minV, int maxV, int v);
    void validate();
    void paint(Painter& p) override;
    void onMouse(const MouseEvent& e) override;
    bool onKey(const KeyEvent& e) override;
    int minV, maxV, value;
    Fn<void()> onChange;
private:
    bool drag_ = false;
    void setFromX(int x);
};

class ProgressBar : public Widget {
public:
    void validate();
    void paint(Painter& p) override;
    int value = 0, maxV = 100;
};

struct ScrollBar {
    Rect track;
    int content = 0;
    int view = 0;
    int pos = 0;
    bool drag = false, hover = false;
    int dragOff = 0;
    bool needed() const { return content > view; }
    Rect thumb() const;
    void paint(Painter& p) const;

    bool mouse(const MouseEvent& e);
    void clamp();
};

void paintEmptyState(Painter& p, Rect r, const char* icon, const char* title, const char* sub);

class ListView : public Widget {
public:
    ListView();
    void validate();
    void paint(Painter& p) override;
    void onMouse(const MouseEvent& e) override;
    bool onKey(const KeyEvent& e) override;

    int rowH = 36;
    int selected = -1;
    int hoverRow = -1;
    int headerH = 0;
    bool emptyHint = true;
    char emptyText[96];
    // Пустой список с картинкой: значок в круге, заголовок и подсказка под ним.
    char emptyIcon[32] = {};
    char emptySub[128] = {};

    Fn<int()> count;
    Fn<void(Painter&, int, Rect, bool, bool)> paintRow;
    Fn<void(Painter&, Rect)> paintHeader;
    Fn<void(int x)> onHeaderClick;
    Fn<void(int)> onSelect;
    Fn<void(int)> onActivate;
    Fn<void(int, int, int)> onContext;
    Fn<bool(const KeyEvent&)> onKeyExtra;
    Fn<void(int)> onDragStart;
    // Нажали на строку (до select) и отпустили без перетаскивания: для выделения нескольких.
    Fn<void(int row, int button)> onPress;
    Fn<void(int row)> onRelease;
    bool inPress = false;

    void select(int i, bool notify = true);
    void ensureVisible(int i);
    void scrollTo(int px) { sb_.pos = px; sb_.clamp(); invalidate(); }
    int scrollPos() const { return sb_.pos; }
    void reset() { selected = -1; hoverRow = -1; sb_.pos = 0; invalidate(); }
    int rowAt(int y) const;
private:
    ScrollBar sb_;
    int dragRow_ = -1, dragX_ = 0, dragY_ = 0;
    void sync();
};

class NavList : public Widget {
public:
    NavList();
    void validate();
    void paint(Painter& p) override;
    void onMouse(const MouseEvent& e) override;
    bool onKey(const KeyEvent& e) override;
    struct Item { char text[48]; char icon[32]; bool header; char badge[12]; };
    static constexpr int MAX = 64;
    Item items[MAX];
    int n = 0;
    int selected = 0;
    int hoverIdx = -1;
    int itemH = 36;
    int add(const char* text, const char* icon, bool header = false);
    Fn<void(int)> onSelect;
    // Правая или средняя кнопка на пункте: индекс, кнопка, точка на экране окна.
    Fn<void(int, int, int, int)> onButton;
    int scroll = 0;
private:
    void syncBar();
    ScrollBar sb_;
};

class Segmented : public Widget {
public:
    Segmented();
    void validate();
    void paint(Painter& p) override;
    void onMouse(const MouseEvent& e) override;
    char items[6][64];
    int n = 0;
    int selected = 0;
    int add(const char* text);
    Fn<void(int)> onChange;
};

class Dropdown : public Widget {
public:
    Dropdown();
    void validate();
    void paint(Painter& p) override;
    void onMouse(const MouseEvent& e) override;
    bool onKey(const KeyEvent& e) override;
    char items[24][48];
    int n = 0;
    int selected = 0;
    int add(const char* text);
    Fn<void(int)> onChange;
};

struct MenuItem {
    const char* text;
    const char* icon;
    const char* shortcut;
    int id;
    bool disabled;
    bool checked;
};

void showMenu(Window* owner, int x, int y, const MenuItem* items, int n, Fn<void(int)> onPick, int minW = 200,
              const Theme* look = nullptr);

namespace clipboard {
void set(const char* s, int len);
const char* get();
int length();
bool empty();
// Картинка. Буфер один: новая запись любого вида заменяет прежнюю, иначе вставка
// отдавала бы то, что скопировали давно. Поверхность переходит буферу.
void setImage(Surface& s);
const Surface* image();
// Пароль и прочее, чему не место в истории (desk/cliphist): лежит только до следующей записи.
void setSecret(const char* s, int len);
// Меняется, когда скопировали новый текст. secret - в буфере пароль, наружу его не отдавать.
u32 serial();
bool secret();
// Что скопировали: текст или картинка (тогда s пустая).
void setHook(void (*hook)(const char* s, int len, const Surface* img));
}

Color roleColor(int role);
}
