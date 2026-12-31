// ЫвакОС - редактор с оформлением: жирный, подчёркивание, размер, цвет,
// выравнивание, заголовки и списки. Оформление хранится на каждый символ.

#pragma once
#include "widgets.hpp"

namespace yvak::doc { class PdfWriter; }

namespace yvak::ui {

enum RtFlag : yvak::u8 { RT_BOLD = 1, RT_UNDER = 2, RT_STRIKE = 4, RT_MONO = 8 };
enum RtAlign : yvak::u8 { AL_P_LEFT = 0, AL_P_CENTER = 1, AL_P_RIGHT = 2 };
enum RtPara : yvak::u8 { PA_ALIGN = 3, PA_HEAD = 12, PA_HEAD_S = 2, PA_BULLET = 16, PA_NUM = 32 };

// Четыре байта на символ: начертание, размер, цвет и свойства абзаца.
struct Attr {
    yvak::u8 flags = 0;
    yvak::u8 size = 16;
    yvak::u8 color = 0;
    yvak::u8 para = 0;
};

constexpr int RT_COLORS = 8;
// В байте цвета младшие три бита - цвет, старшие пять - шрифт: 0 обычный, иначе семейство
// VEC_FAMILY + n - 1. Прежние версии системы такой цвет показывают обычным.
constexpr int RT_FONT_SHIFT = 3, RT_FONTS = 31;
inline int rtFont(const Attr& a) { return a.color >> RT_FONT_SHIFT; }
Color rtColor(int idx);

class RichEdit : public Widget {
public:
    RichEdit();
    ~RichEdit() override;

    void paint(Painter& p) override;
    void onMouse(const MouseEvent& e) override;
    bool onKey(const KeyEvent& e) override;
    void onFocus(bool f) override;
    void onTick() override;
    void setRect(Rect nr) override;
    int cursor(int x, int y) override;

    void setPlain(const char* s, int len);
    const char* text() const { return buf_; }
    const Attr* attrs() const { return attr_; }
    int length() const { return len_; }

    void insertText(const char* s, int n);
    void deleteSelection();
    bool hasSelection() const { return caret_ != anchor_; }
    int  caret() const { return caret_; }
    void setCaret(int off, bool select = false);
    void selectAll();
    void copy();
    void cut();
    void paste();
    bool undo();
    bool redo();
    void clearUndo();

    // Оформление выделенного куска, а если ничего не выделено - того, что
    // будет набрано дальше.
    void toggleFlag(yvak::u8 flag);
    void setSize(int pt);
    void setColor(int idx);
    void setFont(int idx);                // 0 - обычный
    void setAlign(int a);
    void setHeading(int level);
    void toggleList(bool numbered);
    Attr attrAtCaret() const;
    int  paraOf(int off) const;

    int  wordCount() const;
    int  pageCount() const;

    yvak::u8* save(int& outLen) const;
    bool load(const yvak::u8* d, int n);
    // Весь документ на листы w x h пунктов, той же раскладкой, что на экране.
    void writePdf(doc::PdfWriter& out, float w, float h);

    int pageW = 760;         // ширина листа в точках
    int margin = 64;         // поля листа
    bool readOnly = false;
    bool modified = false;
    char placeholder[96];

    Fn<void()> onChange;
    Fn<void()> onCaretMove;

private:
    struct Line { int start, len, top, h, asc, w; yvak::u8 para; };
    struct Op {
        int pos, delLen, insLen, caretBefore, caretAfter;
        char* delText; Attr* delAttr;
        char* insText; Attr* insAttr;
    };

    bool reserve(int n);
    void layout();
    void invalidateLayout() { layoutValid_ = false; }
    const Face* faceAt(const Attr& a) const;
    int  effSize(const Attr& a) const;
    int  measure(int from, int to) const;
    int  runEnd(int i, int stop) const;
    int  lineOf(int off) const;
    int  xOf(int off) const;
    int  offAt(int lineIdx, int x) const;
    int  sheetW() const { return pageW; }
    int  textW() const { return pageW - margin * 2; }
    int  sheetX() const;
    int  indentOf(yvak::u8 para) const { return (para & (PA_BULLET | PA_NUM)) ? 28 : 0; }
    bool boxed(int start) const;
    void pushLine(int start, int end, yvak::u8 para);
    void rawReplace(int pos, int delLen, const char* s, const Attr* at, int n, bool record);
    void applyToRange(int a, int b, void (*fn)(Attr&, int), int arg);
    void moveCaret(int off, bool select);
    void scrollToCaret();
    void paraRange(int off, int& a, int& b) const;
    void pushUndo(Op op);
    void freeOp(Op& op);
    void changed();

    char* buf_ = nullptr;
    Attr* attr_ = nullptr;
    int len_ = 0, cap_ = 0;
    int caret_ = 0, anchor_ = 0;
    int prefX_ = -1;
    bool blink_ = true, dragging_ = false;
    int dragMode_ = 0, dragA_ = 0, dragB_ = 0;

    Attr pending_;
    bool hasPending_ = false;

    Line* ln_ = nullptr;
    int nln_ = 0, capln_ = 0;
    bool layoutValid_ = false;
    int layoutW_ = 0;
    ScrollBar sb_;

    Op* undo_ = nullptr;
    int nUndo_ = 0, posUndo_ = 0;
};
}
