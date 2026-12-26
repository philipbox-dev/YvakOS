// ЫвакОС - эмулятор терминала в духе xterm: разбор вывода программы (UTF-8, ESC, CSI,
// OSC) в сетку ячеек, история прокрутки, второй экран, ответы на запросы. Плюс перевод
// клавиш в последовательности. Чистый модуль, без ядра: тест tests/test_vt.cpp.
#pragma once
#include "../types.h"

namespace yvak::vt {
enum Attr : u16 {
    A_BOLD = 1, A_DIM = 2, A_ITALIC = 4, A_UNDER = 8, A_BLINK = 16, A_INVERSE = 32,
    A_HIDDEN = 64, A_STRIKE = 128,
    A_WIDE = 256,        // широкий символ, занимает и следующую ячейку
    A_WIDE_TAIL = 512,   // вторая половина широкого: не рисуется
};

// Цвет ячейки: 0 - по умолчанию, PAL | N - палитра 0..255, RGB | 0xRRGGBB.
constexpr u32 COLOR_DEFAULT = 0;
constexpr u32 PAL = 0x01000000;
constexpr u32 RGB = 0x02000000;

struct Cell {
    u32 cp = ' ';
    u32 fg = COLOR_DEFAULT;
    u32 bg = COLOR_DEFAULT;
    u16 attr = 0;
};

// Ширина символа в ячейках: 0 (комбинируемые), 1 или 2 (иероглифы, эмодзи).
int charWidth(u32 cp);
// Цвет палитры xterm 0..255 в 0xRRGGBB (первые 16 - базовые, их можно заменить темой).
u32 paletteRgb(int index);

class Screen {
public:
    static constexpr int MAX_COLS = 512;
    static constexpr int MAX_ROWS = 256;

    Screen() = default;
    ~Screen();
    Screen(const Screen&) = delete;
    Screen& operator=(const Screen&) = delete;

    bool init(int cols, int rows, int historyCap = 3000);
    void resize(int cols, int rows);
    void feed(const char* data, int n);

    // Ответы терминала программе (DA, позиция курсора, цвета): забрать и записать ей в ввод.
    int takeReply(char* out, int cap);

    int cols() const { return cols_; }
    int rows() const { return rows_; }
    const Cell* row(int y) const;               // строка видимого экрана, cols() ячеек
    int historyCount() const { return histN_; }
    const Cell* historyRow(int i, int& len) const;   // 0 - самая старая
    int cursorX() const { return cx_; }
    int cursorY() const { return cy_; }
    bool cursorVisible() const { return cursorOn_; }
    bool altScreen() const { return alt_; }
    bool appCursorKeys() const { return appCursor_; }
    bool bracketedPaste() const { return bracketed_; }
    bool synchronized() const { return sync_; }   // программа просит не рисовать до конца кадра
    const char* title() const { return title_; }
    u64 version() const { return version_; }
    // Программа положила текст в буфер обмена (OSC 52): забрать один раз. Длина или -1.
    int takeClipboard(char* out, int cap);
    // Цвета по умолчанию для ответов на OSC 10/11 (программы так узнают тёмную тему).
    void setDefaultColors(u32 fgRgb, u32 bgRgb) { defFg_ = fgRgb; defBg_ = bgRgb; }

private:
    enum State : u8 { GROUND, ESC, ESC_CHARSET, CSI, OSC, OSC_ESC, STRING, STRING_ESC };
    static constexpr int MAX_PARAMS = 32;
    static constexpr int OSC_CAP = 16 * 1024;   // OSC 52 несёт текст целиком в base64
    static constexpr int REPLY_CAP = 512;

    struct Saved { int x = 0, y = 0; Cell pen; bool decGraphics = false; };

    Cell* main_ = nullptr;
    Cell* altBuf_ = nullptr;
    Cell* scr_ = nullptr;           // текущий экран: main_ или altBuf_
    int cols_ = 0, rows_ = 0;

    Cell** hist_ = nullptr;         // кольцо строк, ушедших вверх с основного экрана
    u16* histLen_ = nullptr;
    int histCap_ = 0, histHead_ = 0, histN_ = 0;

    int cx_ = 0, cy_ = 0;
    bool wrapNext_ = false;
    int top_ = 0, bot_ = 0;         // область прокрутки, включительно
    Cell pen_;                      // текущие цвета и атрибуты
    Saved saved_, savedAlt_;
    bool alt_ = false, cursorOn_ = true, autowrap_ = true, appCursor_ = false;
    bool bracketed_ = false, sync_ = false, insert_ = false, decGraphics_ = false;
    u32 lastCp_ = ' ';

    State st_ = GROUND;
    u32 utfCp_ = 0;
    int utfLeft_ = 0;
    int params_[MAX_PARAMS] = {};
    bool colon_[MAX_PARAMS] = {};   // параметр отделён двоеточием от предыдущего (38:2:r:g:b)
    int nparams_ = 0;
    bool paramStarted_ = false;
    char priv_ = 0;                 // '?', '>', '=' после CSI
    char inter_ = 0;                // промежуточный байт (' ', '$', '!')
    char osc_[OSC_CAP] = {};
    int oscLen_ = 0;

    char reply_[REPLY_CAP] = {};
    int replyLen_ = 0;
    char title_[128] = {};
    char* clip_ = nullptr;          // OSC 52: ждёт, пока окно заберёт
    int clipLen_ = -1;
    u32 defFg_ = 0xD8D8D8, defBg_ = 0x101010;
    u64 version_ = 0;

    Cell blank() const;
    Cell& at(int x, int y) { return scr_[y * cols_ + x]; }
    void clearCells(int y, int x0, int x1);
    void scrollUp(int n);
    void scrollDown(int n);
    void pushHistory(const Cell* line);
    void lineFeed();
    void put(u32 cp);
    void execute(u8 c);
    void escDispatch(u8 c);
    void csiDispatch(u8 c);
    void oscDispatch();
    void sgr();
    void setMode(int mode, bool on);
    void switchAlt(bool on, bool saveCursor);
    void reply(const char* s);
    void replyNum(int v);
    int param(int i, int def) const;
    void clampCursor();
};

// Клавиши, которые программа не получает символом.
enum Key : u8 {
    K_NONE, K_UP, K_DOWN, K_LEFT, K_RIGHT, K_HOME, K_END, K_PGUP, K_PGDN, K_INS, K_DEL,
    K_ENTER, K_TAB, K_BACKSPACE, K_ESC,
    K_F1, K_F2, K_F3, K_F4, K_F5, K_F6, K_F7, K_F8, K_F9, K_F10, K_F11, K_F12,
};
enum Mod : u8 { M_SHIFT = 1, M_ALT = 2, M_CTRL = 4 };

// Нажатие в байты для программы. key - K_*, иначе символ cp. Возвращает длину (до 16).
int encodeKey(Key key, u32 cp, u8 mods, bool appCursor, char* out);
}
