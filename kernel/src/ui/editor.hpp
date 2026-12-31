// ЫвакОС - многострочный текстовый редактор (виджет).

#pragma once
#include "widgets.hpp"

namespace yvak::ui {
class TextEditor : public Widget {
public:
    TextEditor();
    ~TextEditor() override;

    void paint(Painter& p) override;
    void onMouse(const MouseEvent& e) override;
    bool onKey(const KeyEvent& e) override;
    void onFocus(bool f) override;
    void onTick() override;
    void setRect(Rect nr) override;
    int cursor(int x, int y) override;

    void setText(const char* s, int len);
    const char* text() const { return buf_; }
    int length() const { return len_; }
    void insertText(const char* s, int n);
    void clearUndo();
    bool undo();
    bool redo();
    void selectAll();
    void copy();
    void cut();
    void paste();
    void deleteSelection();
    bool hasSelection() const { return caret_ != anchor_; }
    int caret() const { return caret_; }
    int anchor() const { return anchor_; }
    void setCaret(int off, bool select = false);
    void selectRange(int a, int b);
    void caretLineCol(int& line, int& col) const;
    int lineCount() const;
    void gotoLine(int line);

    bool find(const char* needle, bool forward = true, bool caseInsensitive = true);
    int replaceAll(const char* needle, const char* with, bool caseInsensitive = true);
    void scrollToCaret();

    // Для миникарты: видимые строки и прокрутка в пикселях.
    int scrollPos() const { return sb_.pos; }
    void scrollTo(int px);
    int visualCount();
    int visualStart(int v) const { return vl_[v]; }
    int visualEnd(int v) const { return lineEnd(v); }
    int linePx() const { return lineH(); }
    int viewHeight() const { return textArea().h; }

    // Строки с ошибками (с 1): красная точка на полях и подкраска строки.
    static constexpr int MAX_MARKS = 32;
    int marks[MAX_MARKS];
    int nmarks = 0;
    // Отладка: точки останова (строки с 1, красный кружок на полях) и строка, на которой
    // стоит программа (execLine, 0 - нигде). Клик по полям зовёт onGutterClick(строка).
    static constexpr int MAX_BREAKS = 64;
    int breaks[MAX_BREAKS];
    int nbreaks = 0;
    int execLine = 0;
    Fn<void(int)> onGutterClick;
    int lineAtY(int y);
    // Где курсор в координатах виджета: низ строки и её высота (для списка подсказок).
    bool caretPos(int& x, int& y, int& h);

    bool wrap = true;
    bool lineNumbers = false;
    bool readOnly = false;
    bool highlightLine = false;
    bool autoIndent = true;
    bool indentGuides = false;      // тонкие линии по ступеням отступа
    bool spell = false;             // волна под словами с ошибкой (ui/spell.hpp)
    bool matchBrackets = false;     // рамка у скобки под курсором и у её пары
    int tabSize = 4;
    const Face* font = nullptr;
    int padding = 14;
    bool modified = false;
    bool border = false;
    char placeholder[96];

    Fn<void(const char* s, int n, u8* cls)> highlighter;
    Color palette[8];
    // Цветовая схема редактора поверх темы: фон card, текст text, выделение selText,
    // курсор accent. nullptr - как у всей системы.
    const Theme* scheme = nullptr;

    // Клавиша раньше редактора. Вернул true: нажатие съедено, так Enter становится отправкой.
    Fn<bool(const KeyEvent&)> onKeyHook;
    Fn<void()> onChange;
    Fn<void()> onCaretMove;
    Fn<void(int)> onZoom;

private:
    bool bracketPair(int& a, int& b) const;
    char* buf_ = nullptr;
    int len_ = 0, cap_ = 0;
    int caret_ = 0, anchor_ = 0;
    int prefX_ = -1;
    bool blink_ = true;
    bool dragging_ = false;
    int dragMode_ = 0;
    int dragA_ = 0, dragB_ = 0;

    int* vl_ = nullptr;
    int nvl_ = 0, capvl_ = 0;
    bool layoutValid_ = false;
    int layoutW_ = 0;
    int scrollX_ = 0;
    ScrollBar sb_;

    struct Op { int pos; char* del; int delLen; char* ins; int insLen; int caretBefore, caretAfter; u64 t; };
    Op* undo_ = nullptr;
    int nUndo_ = 0, posUndo_ = 0;

    bool reserve(int n);
    void layout();
    int lineH() const;
    int gutterW() const;
    Rect textArea() const;
    int visualLineOf(int off) const;
    int lineEnd(int vl) const;
    int offsetAt(int x, int y);
    int xOf(int off);
    void rawReplace(int pos, int delLen, const char* ins, int insLen, bool record);
    void pushUndo(int pos, const char* del, int delLen, const char* ins, int insLen, int cb, int ca);
    void changed();
    void moveCaret(int off, bool select);
    void indentSelection(bool back);
    void paintSpelling(Painter& p, int s, int e, int x, int y);
    void contextMenu(int x, int y);
};

void highlightGeneric(const char* s, int n, u8* cls, const char* const* kw, const char* const* types,
                      const char* const* builtins, char lineComment, bool slashComments);
void highlightYScript(const char* s, int n, u8* cls);
void highlightC(const char* s, int n, u8* cls);
void highlightCpp(const char* s, int n, u8* cls);
void highlightJs(const char* s, int n, u8* cls);
void highlightPython(const char* s, int n, u8* cls);
void highlightShell(const char* s, int n, u8* cls);
void highlightJson(const char* s, int n, u8* cls);
void highlightIni(const char* s, int n, u8* cls);
void highlightMarkdown(const char* s, int n, u8* cls);
void highlightHtml(const char* s, int n, u8* cls);
void setupCodePalette(TextEditor* ed);
}
