// ЫвакОС - веб-движок: документ (DOM), стили, вёрстка.

#pragma once
#include "../types.h"

namespace yvak::web {
using yvak::u8;
using yvak::u16;
using yvak::u32;
using yvak::u64;
using yvak::i64;

struct Arena {
    struct Chunk { Chunk* next; u64 used, cap; };
    Chunk* head = nullptr;
    u64 total = 0;
    void* alloc(u64 n);
    char* dup(const char* s, int len = -1);
    void freeAll();
};

enum Tag : u16 {
    T_UNKNOWN = 0, T_TEXT, T_ROOT,
    T_HTML, T_HEAD, T_BODY, T_TITLE, T_META, T_LINK, T_STYLE, T_SCRIPT, T_NOSCRIPT, T_BASE,
    T_DIV, T_P, T_SPAN, T_A, T_B, T_STRONG, T_I, T_EM, T_U, T_S, T_DEL, T_INS, T_SMALL, T_BIG,
    T_CODE, T_PRE, T_KBD, T_SAMP, T_TT, T_VAR, T_SUB, T_SUP, T_BR, T_HR, T_IMG,
    T_H1, T_H2, T_H3, T_H4, T_H5, T_H6,
    T_UL, T_OL, T_LI, T_DL, T_DT, T_DD, T_MENU,
    T_TABLE, T_THEAD, T_TBODY, T_TFOOT, T_TR, T_TD, T_TH, T_CAPTION, T_COL, T_COLGROUP,
    T_FORM, T_INPUT, T_BUTTON, T_SELECT, T_OPTION, T_OPTGROUP, T_TEXTAREA, T_LABEL, T_FIELDSET, T_LEGEND,
    T_BLOCKQUOTE, T_CENTER, T_FONT, T_NAV, T_HEADER, T_FOOTER, T_MAIN, T_SECTION, T_ARTICLE,
    T_ASIDE, T_FIGURE, T_FIGCAPTION, T_ADDRESS, T_IFRAME, T_SVG, T_CANVAS, T_VIDEO, T_AUDIO,
    T_TEMPLATE, T_DETAILS, T_SUMMARY, T_MARK, T_ABBR, T_CITE, T_Q, T_TIME, T_PICTURE, T_SOURCE,
    T_NOBR, T_WBR, T_DIALOG, T_OBJECT, T_EMBED, T_MAP, T_AREA, T_HGROUP, T_DFN, T_BDI, T_BDO, T_DATA,
    T_COUNT
};
Tag tagFromName(const char* name, int len);
const char* tagName(u16 tag);

struct Attr { const char* name; const char* value; };

struct Style;

struct Node {
    u16 tag = T_UNKNOWN;
    Node* parent = nullptr;
    Node* first = nullptr;
    Node* last = nullptr;
    Node* next = nullptr;
    const char* name = nullptr;
    const char* text = nullptr;
    int textLen = 0;
    Attr* attrs = nullptr;
    int nattrs = 0;
    const char* id = nullptr;
    const char** classes = nullptr;
    int nclasses = 0;
    Style* style = nullptr;

    char* value = nullptr;
    int valueLen = 0, valueCap = 0;
    bool checked = false;
    int selIndex = 0;
    int imgIndex = -1;

    u32 iGen = 0;
    int iMin = 0, iMax = 0;
    void* js = nullptr;
    int gx = 0, gy = 0, gw = 0, gh = 0;
    u32 ggen = 0;
    const char* attr(const char* n) const;
    bool hasAttr(const char* n) const;
    bool isElement() const { return tag != T_TEXT && tag != T_ROOT; }
};

enum Display : u8 {
    D_NONE, D_BLOCK, D_INLINE, D_INLINE_BLOCK, D_LIST_ITEM, D_TABLE, D_TABLE_ROW, D_TABLE_CELL,
    D_TABLE_GROUP, D_TABLE_CAPTION, D_FLEX, D_CONTENTS, D_INLINE_TABLE
};
enum TextAlign : u8 { A_LEFT, A_CENTER, A_RIGHT, A_JUSTIFY };
enum ListStyle : u8 { L_NONE, L_DISC, L_CIRCLE, L_SQUARE, L_DECIMAL, L_LOWER_ALPHA, L_UPPER_ALPHA, L_LOWER_ROMAN, L_UPPER_ROMAN };
enum WhiteSpace : u8 { WS_NORMAL, WS_NOWRAP, WS_PRE, WS_PRE_WRAP, WS_PRE_LINE };
enum VAlign : u8 { V_BASELINE, V_SUB, V_SUPER, V_MIDDLE, V_TOP, V_BOTTOM };

struct Style {
    u8  display = D_INLINE;
    u16 fontSize = 16;
    u16 weight = 400;
    bool italic = false, underline = false, strike = false, mono = false;
    u8  ws = WS_NORMAL;
    bool breakWord = false;   // overflow-wrap / word-break: можно рвать слово
    bool hidden = false;
    u8  align = A_LEFT;
    u8  listStyle = L_DISC;
    bool listInside = false;
    u8  transform = 0;
    u8  floatSide = 0;
    u8  clear = 0;
    u8  valign = V_BASELINE;
    u8  position = 0;
    bool flexCol = false;
    bool borderBox = false;
    bool collapse = false;
    u32 color = 0xFF1B1F27;
    u32 bg = 0;
    i16 radius = 0;
    i16 lineHeight = 0;
    i16 m[4] = {0, 0, 0, 0};
    bool mAutoL = false, mAutoR = false;
    i16 p[4] = {0, 0, 0, 0};
    u8  bw[4] = {0, 0, 0, 0};
    u32 bc[4] = {0, 0, 0, 0};
    i16 width = -1;
    u8  widthPct = 0;
    i16 minWidth = -1;
    i16 maxWidth = -1;
    u8  maxWidthPct = 0;
    i16 height = -1;
    i16 minHeight = -1;
    i16 textIndent = 0;
    i16 spacing = -1;
    u8  overflow = 0;
    i16 widthAdd = 0;

    bool flexBox = false;
    bool flexWrap = false;
    u8  grow = 0, shrink = 1;
    i16 basis = -1;
    u8  basisPct = 0;
    u8  justify = 0;
    u8  alignItems = 0;
    u8  alignSelf = 255;
    i16 gapCol = 0, gapRow = 0;
    u8  gridCols = 0;
    u16 gridTracks = 0;
    i8  gcStart = 0, gcEnd = 0;
    u8  gcSpan = 0;
    i16 gridMin = 0;
    bool grid = false;
    i16 inset[4] = { -32768, -32768, -32768, -32768 };   // top right bottom left, -32768 = auto
    u8  insetPct = 0;
    i16 tx = 0, ty = 0;                                   // transform: translate
    u8  txPct = 0;
    i16 zIndex = 0;
    const void* vars = nullptr;
    // background-image: адрес в таблице cssUrl, размер, место и повтор картинки.
    u16 bgImg = 0;
    u8  bgSize = 0;          // 0 auto, 1 cover, 2 contain, 3 заданный
    u8  bgSzFlags = 0;       // 1 ширина в %, 2 высота в %, 4 ширина auto, 8 высота auto
    u8  bgPosFlags = 3;      // 1 x в %, 2 y в %
    u8  bgRepeat = 0;        // 0 repeat, 1 no-repeat, 2 repeat-x, 3 repeat-y
    i16 bgSzW = 0, bgSzH = 0, bgPosX = 0, bgPosY = 0;
    int bgIdx = -2;          // номер картинки страницы (-2 ещё не искали)
};

// Адрес картинки фона по номеру из Style::bgImg (0 - нет).
const char* cssUrl(u16 h);

constexpr i16 INSET_AUTO = -32768;

struct StyleSet;

StyleSet* cssNew(Arena& a, int viewportW);

void cssAdd(StyleSet* set, const char* src, u64 len);

void computeStyles(StyleSet* set, Node* root);
// Селекторы для скриптов: -1 - селектор не разобрали.
int cssQuery(StyleSet* set, Node* root, const char* sel, Node** out, int max);
int cssMatches(StyleSet* set, const char* sel, Node* e);
int  cssRuleCount(const StyleSet* set);
bool cssStateful(const StyleSet* set);

enum GridKind : u8 { GT_PX, GT_PCT, GT_FR, GT_AUTO };
struct GridTrack { float v, mn; u8 kind; };
struct GridTracks { u8 n; GridTrack t[24]; };
const GridTracks* gridTracks(u16 handle);

bool cssColor(const char* s, int len, u32& out);

struct Page;

Node* parseHtml(Arena& a, const char* src, u64 len);

const char* toUtf8(Arena& a, const char* src, u64 len, const char* charset, u64& outLen);

void sniffCharset(const char* src, u64 len, char* out, int cap);

Node* findFirst(Node* root, u16 tag);

// Для скриптов: создание узлов, атрибуты, фрагменты HTML.
Node* newElement(Arena& a, const char* name);
Node* newText(Arena& a, const char* s, int len);
void  setAttr(Arena& a, Node* n, const char* name, const char* value);
void  removeAttr(Arena& a, Node* n, const char* name);
Node* parseFragment(Arena& a, const char* s, u64 len);
void  serialize(const Node* n, bool outer, void (*put)(void*, const char*, int), void* ctx);

int collectText(const Node* n, char* out, int cap);
}
