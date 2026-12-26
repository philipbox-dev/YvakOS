// ЫвакОС - эмулятор терминала: разбор потока по схеме Пола Уильямса (vt100.net), только
// то, чем пользуются живые программы (Ink в Claude Code, bash, vim, htop).
#include "vt.hpp"

namespace yvak::vt {
namespace {
int imin(int a, int b) { return a < b ? a : b; }
int imax(int a, int b) { return a > b ? a : b; }
int iclamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void copyCells(Cell* dst, const Cell* src, int n) { for (int i = 0; i < n; ++i) dst[i] = src[i]; }
void moveCells(Cell* dst, const Cell* src, int n) {
    if (dst < src) for (int i = 0; i < n; ++i) dst[i] = src[i];
    else for (int i = n - 1; i >= 0; --i) dst[i] = src[i];
}

struct Range { u32 lo, hi; };
// Широкие (East Asian Wide/Fullwidth и эмодзи) - самые ходовые диапазоны.
const Range kWide[] = {
    {0x1100, 0x115F}, {0x231A, 0x231B}, {0x2329, 0x232A}, {0x23E9, 0x23EC}, {0x23F0, 0x23F0},
    {0x23F3, 0x23F3}, {0x25FD, 0x25FE}, {0x2614, 0x2615}, {0x2648, 0x2653}, {0x267F, 0x267F},
    {0x2693, 0x2693}, {0x26A1, 0x26A1}, {0x26AA, 0x26AB}, {0x26BD, 0x26BE}, {0x26C4, 0x26C5},
    {0x26CE, 0x26CE}, {0x26D4, 0x26D4}, {0x26EA, 0x26EA}, {0x26F2, 0x26F3}, {0x26F5, 0x26F5},
    {0x26FA, 0x26FA}, {0x26FD, 0x26FD}, {0x2705, 0x2705}, {0x270A, 0x270B}, {0x2728, 0x2728},
    {0x274C, 0x274C}, {0x274E, 0x274E}, {0x2753, 0x2755}, {0x2757, 0x2757}, {0x2795, 0x2797},
    {0x27B0, 0x27B0}, {0x27BF, 0x27BF}, {0x2B1B, 0x2B1C}, {0x2B50, 0x2B50}, {0x2B55, 0x2B55},
    {0x2E80, 0x303E}, {0x3041, 0x33FF}, {0x3400, 0x4DBF}, {0x4E00, 0x9FFF}, {0xA000, 0xA4CF},
    {0xA960, 0xA97F}, {0xAC00, 0xD7A3}, {0xF900, 0xFAFF}, {0xFE10, 0xFE19}, {0xFE30, 0xFE6F},
    {0xFF00, 0xFF60}, {0xFFE0, 0xFFE6}, {0x1F004, 0x1F004}, {0x1F0CF, 0x1F0CF}, {0x1F18E, 0x1F18E},
    {0x1F191, 0x1F19A}, {0x1F200, 0x1F251}, {0x1F300, 0x1F64F}, {0x1F680, 0x1F6FF},
    {0x1F7E0, 0x1F7EB}, {0x1F900, 0x1F9FF}, {0x1FA70, 0x1FAFF}, {0x20000, 0x3FFFD},
};
const Range kZero[] = {
    {0x0300, 0x036F}, {0x0483, 0x0489}, {0x0591, 0x05BD}, {0x0610, 0x061A}, {0x064B, 0x065F},
    {0x1AB0, 0x1AFF}, {0x1DC0, 0x1DFF}, {0x200B, 0x200F}, {0x202A, 0x202E}, {0x2060, 0x2064},
    {0x20D0, 0x20FF}, {0xFE00, 0xFE0F}, {0xFE20, 0xFE2F}, {0xFEFF, 0xFEFF}, {0xE0100, 0xE01EF},
};
bool inRanges(u32 cp, const Range* r, int n) {
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (cp < r[m].lo) hi = m - 1;
        else if (cp > r[m].hi) lo = m + 1;
        else return true;
    }
    return false;
}

// DEC Special Graphics (ESC ( 0): псевдографика рамок для 0x60..0x7E.
const u16 kDecGraphics[31] = {
    0x25C6, 0x2592, 0x2409, 0x240C, 0x240D, 0x240A, 0x00B0, 0x00B1, 0x2424, 0x240B, 0x2518,
    0x2510, 0x250C, 0x2514, 0x253C, 0x23BA, 0x23BB, 0x2500, 0x23BC, 0x23BD, 0x251C, 0x2524,
    0x2534, 0x252C, 0x2502, 0x2264, 0x2265, 0x03C0, 0x2260, 0x00A3, 0x00B7,
};

const u32 kBase16[16] = {
    0x000000, 0xCD3131, 0x0DBC79, 0xE5E510, 0x2472C8, 0xBC3FBC, 0x11A8CD, 0xE5E5E5,
    0x666666, 0xF14C4C, 0x23D18B, 0xF5F543, 0x3B8EEA, 0xD670D6, 0x29B8DB, 0xFFFFFF,
};

int putNum(char* out, int v) {
    char d[12]; int n = 0;
    if (v < 0) v = 0;
    do { d[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    for (int i = 0; i < n; ++i) out[i] = d[n - 1 - i];
    return n;
}
}

int charWidth(u32 cp) {
    if (cp < 0x300) return 1;
    if (inRanges(cp, kZero, sizeof(kZero) / sizeof(kZero[0]))) return 0;
    if (inRanges(cp, kWide, sizeof(kWide) / sizeof(kWide[0]))) return 2;
    return 1;
}

u32 paletteRgb(int i) {
    if (i < 0) i = 0;
    if (i < 16) return kBase16[i];
    if (i < 232) {
        static const u8 lv[6] = { 0, 95, 135, 175, 215, 255 };
        int v = i - 16;
        return ((u32)lv[v / 36] << 16) | ((u32)lv[(v / 6) % 6] << 8) | lv[v % 6];
    }
    if (i < 256) { u32 g = 8 + 10 * (u32)(i - 232); return (g << 16) | (g << 8) | g; }
    return 0xFFFFFF;
}

// ---- экран ----

Screen::~Screen() {
    delete[] clip_;
    delete[] main_;
    delete[] altBuf_;
    if (hist_) for (int i = 0; i < histCap_; ++i) delete[] hist_[i];
    delete[] hist_;
    delete[] histLen_;
}

bool Screen::init(int cols, int rows, int historyCap) {
    cols_ = iclamp(cols, 2, MAX_COLS);
    rows_ = iclamp(rows, 2, MAX_ROWS);
    main_ = new Cell[cols_ * rows_];
    altBuf_ = new Cell[cols_ * rows_];
    histCap_ = imax(0, historyCap);
    if (histCap_) {
        hist_ = new Cell*[histCap_];
        histLen_ = new u16[histCap_];
        if (hist_) for (int i = 0; i < histCap_; ++i) hist_[i] = nullptr;
    }
    if (!main_ || !altBuf_ || (histCap_ && (!hist_ || !histLen_))) return false;
    scr_ = main_;
    top_ = 0; bot_ = rows_ - 1;
    ++version_;
    return true;
}

Cell Screen::blank() const {
    Cell c;
    c.bg = pen_.bg;          // стирание цветом фона, как в xterm (BCE)
    return c;
}

const Cell* Screen::row(int y) const { return scr_ + iclamp(y, 0, rows_ - 1) * cols_; }

const Cell* Screen::historyRow(int i, int& len) const {
    len = 0;
    if (i < 0 || i >= histN_) return nullptr;
    int slot = (histHead_ + i) % histCap_;
    len = histLen_[slot];
    return hist_[slot];
}

void Screen::pushHistory(const Cell* line) {
    if (!histCap_) return;
    int len = cols_;
    while (len > 0 && line[len - 1].cp == ' ' && line[len - 1].bg == COLOR_DEFAULT && !line[len - 1].attr) --len;
    int slot = (histHead_ + histN_) % histCap_;
    if (histN_ == histCap_) { slot = histHead_; histHead_ = (histHead_ + 1) % histCap_; }
    else ++histN_;
    delete[] hist_[slot];
    hist_[slot] = len ? new Cell[len] : nullptr;
    if (hist_[slot]) copyCells(hist_[slot], line, len);
    histLen_[slot] = (u16)(hist_[slot] ? len : 0);
}

void Screen::clearCells(int y, int x0, int x1) {
    Cell b = blank();
    for (int x = imax(0, x0); x < imin(cols_, x1); ++x) at(x, y) = b;
}

void Screen::scrollUp(int n) {
    n = imin(n, bot_ - top_ + 1);
    if (n <= 0) return;
    // С основного экрана при полной области строки уходят в историю, как в xterm.
    if (!alt_ && top_ == 0) for (int i = 0; i < n; ++i) pushHistory(scr_ + (top_ + i) * cols_);
    moveCells(scr_ + top_ * cols_, scr_ + (top_ + n) * cols_, (bot_ - top_ + 1 - n) * cols_);
    for (int y = bot_ - n + 1; y <= bot_; ++y) clearCells(y, 0, cols_);
}

void Screen::scrollDown(int n) {
    n = imin(n, bot_ - top_ + 1);
    if (n <= 0) return;
    moveCells(scr_ + (top_ + n) * cols_, scr_ + top_ * cols_, (bot_ - top_ + 1 - n) * cols_);
    for (int y = top_; y < top_ + n; ++y) clearCells(y, 0, cols_);
}

void Screen::lineFeed() {
    wrapNext_ = false;
    if (cy_ == bot_) scrollUp(1);
    else if (cy_ < rows_ - 1) ++cy_;
}

void Screen::clampCursor() {
    cx_ = iclamp(cx_, 0, cols_ - 1);
    cy_ = iclamp(cy_, 0, rows_ - 1);
}

void Screen::resize(int cols, int rows) {
    cols = iclamp(cols, 2, MAX_COLS);
    rows = iclamp(rows, 2, MAX_ROWS);
    if (cols == cols_ && rows == rows_) return;
    Cell* nm = new Cell[cols * rows];
    Cell* na = new Cell[cols * rows];
    if (!nm || !na) { delete[] nm; delete[] na; return; }
    // Основной экран прижимаем к курсору: лишние строки сверху уходят в историю.
    int drop = imax(0, (alt_ ? saved_.y : cy_) + 1 - rows);
    for (int y = 0; y < drop; ++y) pushHistory(main_ + y * cols_);
    for (int y = 0; y < rows && y + drop < rows_; ++y) copyCells(nm + y * cols, main_ + (y + drop) * cols_, imin(cols, cols_));
    for (int y = 0; y < rows && y < rows_; ++y) copyCells(na + y * cols, altBuf_ + y * cols_, imin(cols, cols_));
    delete[] main_; delete[] altBuf_;
    main_ = nm; altBuf_ = na;
    scr_ = alt_ ? altBuf_ : main_;
    if (alt_) saved_.y -= drop; else cy_ -= drop;
    cols_ = cols; rows_ = rows;
    top_ = 0; bot_ = rows_ - 1;
    wrapNext_ = false;
    clampCursor();
    saved_.x = iclamp(saved_.x, 0, cols_ - 1);
    saved_.y = iclamp(saved_.y, 0, rows_ - 1);
    ++version_;
}

void Screen::put(u32 cp) {
    if (decGraphics_ && cp >= 0x60 && cp <= 0x7E) cp = kDecGraphics[cp - 0x60];
    int w = charWidth(cp);
    if (w == 0) return;                       // комбинируемые знаки не рисуем отдельно
    if (wrapNext_ && autowrap_) { cx_ = 0; lineFeed(); }
    wrapNext_ = false;
    if (w == 2 && cx_ == cols_ - 1) {        // широкий не влез в конец строки
        if (!autowrap_) return;
        clearCells(cy_, cx_, cols_);
        cx_ = 0; lineFeed();
    }
    if (insert_) {
        Cell* r = scr_ + cy_ * cols_;
        moveCells(r + cx_ + w, r + cx_, cols_ - cx_ - w);
    }
    // Затираем половину широкого символа - вторую половину чистим.
    if (at(cx_, cy_).attr & A_WIDE_TAIL && cx_ > 0) at(cx_ - 1, cy_) = blank();
    int end = cx_ + w - 1;
    if (end + 1 < cols_ && (at(end, cy_).attr & A_WIDE)) at(end + 1, cy_) = blank();
    Cell c = pen_;
    c.cp = cp;
    c.attr = (u16)(pen_.attr & ~(A_WIDE | A_WIDE_TAIL));
    if (w == 2) c.attr |= A_WIDE;
    at(cx_, cy_) = c;
    if (w == 2) {
        Cell t = c;
        t.cp = 0;
        t.attr = (u16)((c.attr & ~A_WIDE) | A_WIDE_TAIL);
        at(cx_ + 1, cy_) = t;
    }
    lastCp_ = cp;
    if (cx_ + w >= cols_) { cx_ = cols_ - 1; wrapNext_ = true; }
    else cx_ += w;
}

void Screen::reply(const char* s) {
    while (*s && replyLen_ < REPLY_CAP) reply_[replyLen_++] = *s++;
}

void Screen::replyNum(int v) {
    char b[12]; int n = putNum(b, v);
    for (int i = 0; i < n && replyLen_ < REPLY_CAP; ++i) reply_[replyLen_++] = b[i];
}

int Screen::takeReply(char* out, int cap) {
    int n = imin(cap, replyLen_);
    for (int i = 0; i < n; ++i) out[i] = reply_[i];
    for (int i = n; i < replyLen_; ++i) reply_[i - n] = reply_[i];
    replyLen_ -= n;
    return n;
}

int Screen::param(int i, int def) const {
    if (i >= nparams_ || params_[i] <= 0) return def;
    return params_[i];
}

void Screen::execute(u8 c) {
    switch (c) {
        case 0x07: break;                                          // звонок
        case 0x08: if (cx_ > 0) --cx_; wrapNext_ = false; break;
        case 0x09: {
            int nx = (cx_ / 8 + 1) * 8;
            cx_ = imin(nx, cols_ - 1);
            wrapNext_ = false;
            break;
        }
        case 0x0A: case 0x0B: case 0x0C: lineFeed(); break;
        case 0x0D: cx_ = 0; wrapNext_ = false; break;
        case 0x0E: case 0x0F: break;                               // SO/SI: наборы G1 не держим
        default: break;
    }
}

void Screen::switchAlt(bool on, bool saveCursor) {
    if (on == alt_) return;
    if (on) {
        if (saveCursor) { saved_.x = cx_; saved_.y = cy_; saved_.pen = pen_; saved_.decGraphics = decGraphics_; }
        alt_ = true;
        scr_ = altBuf_;
        Cell b; for (int i = 0; i < cols_ * rows_; ++i) altBuf_[i] = b;
    } else {
        alt_ = false;
        scr_ = main_;
        if (saveCursor) { cx_ = saved_.x; cy_ = saved_.y; pen_ = saved_.pen; decGraphics_ = saved_.decGraphics; }
    }
    top_ = 0; bot_ = rows_ - 1;
    wrapNext_ = false;
    clampCursor();
}

void Screen::setMode(int mode, bool on) {
    if (priv_ == '?') {
        switch (mode) {
            case 1: appCursor_ = on; break;
            case 7: autowrap_ = on; break;
            case 25: cursorOn_ = on; break;
            case 47: case 1047: switchAlt(on, false); break;
            case 1048:
                if (on) { saved_.x = cx_; saved_.y = cy_; saved_.pen = pen_; }
                else { cx_ = saved_.x; cy_ = saved_.y; pen_ = saved_.pen; clampCursor(); }
                break;
            case 1049: switchAlt(on, true); break;
            case 2004: bracketed_ = on; break;
            case 2026: sync_ = on; break;
            default: break;                                         // мышь и прочее - пока нет
        }
    } else if (mode == 4) insert_ = on;
}

void Screen::sgr() {
    if (nparams_ == 0) { pen_ = Cell(); return; }
    for (int i = 0; i < nparams_; ++i) {
        int p = params_[i];
        // Подпараметры через двоеточие (4:3, 38:2::r:g:b) - отдельная группа.
        int groupEnd = i + 1;
        while (groupEnd < nparams_ && colon_[groupEnd]) ++groupEnd;
        int sub = groupEnd - i - 1;
        if (p == 38 || p == 48 || p == 58) {
            u32 col = COLOR_DEFAULT;
            int next = i + 1;
            if (sub > 0) {                                          // 38:5:N или 38:2:[cs:]r:g:b
                if (params_[i + 1] == 5 && sub >= 2) col = PAL | (u32)(params_[i + 2] & 0xFF);
                else if (params_[i + 1] == 2 && sub >= 4) {
                    int b0 = sub >= 5 ? i + 3 : i + 2;
                    col = RGB | ((u32)(params_[b0] & 0xFF) << 16) | ((u32)(params_[b0 + 1] & 0xFF) << 8) | (u32)(params_[b0 + 2] & 0xFF);
                }
                next = groupEnd;
            } else if (i + 1 < nparams_) {                          // 38;5;N или 38;2;r;g;b
                if (params_[i + 1] == 5 && i + 2 < nparams_) { col = PAL | (u32)(params_[i + 2] & 0xFF); next = i + 3; }
                else if (params_[i + 1] == 2 && i + 4 < nparams_) {
                    col = RGB | ((u32)(params_[i + 2] & 0xFF) << 16) | ((u32)(params_[i + 3] & 0xFF) << 8) | (u32)(params_[i + 4] & 0xFF);
                    next = i + 5;
                } else next = i + 2;
            }
            if (p == 38) pen_.fg = col;
            else if (p == 48) pen_.bg = col;                        // 58 - цвет подчёркивания, не храним
            i = next - 1;
            continue;
        }
        if (p == 4 && sub > 0) {                                    // 4:0 - без подчёркивания
            if (params_[i + 1] == 0) pen_.attr &= (u16)~A_UNDER; else pen_.attr |= A_UNDER;
            i = groupEnd - 1;
            continue;
        }
        switch (p) {
            case 0: pen_ = Cell(); break;
            case 1: pen_.attr |= A_BOLD; break;
            case 2: pen_.attr |= A_DIM; break;
            case 3: pen_.attr |= A_ITALIC; break;
            case 4: case 21: pen_.attr |= A_UNDER; break;
            case 5: case 6: pen_.attr |= A_BLINK; break;
            case 7: pen_.attr |= A_INVERSE; break;
            case 8: pen_.attr |= A_HIDDEN; break;
            case 9: pen_.attr |= A_STRIKE; break;
            case 22: pen_.attr &= (u16)~(A_BOLD | A_DIM); break;
            case 23: pen_.attr &= (u16)~A_ITALIC; break;
            case 24: pen_.attr &= (u16)~A_UNDER; break;
            case 25: pen_.attr &= (u16)~A_BLINK; break;
            case 27: pen_.attr &= (u16)~A_INVERSE; break;
            case 28: pen_.attr &= (u16)~A_HIDDEN; break;
            case 29: pen_.attr &= (u16)~A_STRIKE; break;
            case 39: pen_.fg = COLOR_DEFAULT; break;
            case 49: pen_.bg = COLOR_DEFAULT; break;
            default:
                if (p >= 30 && p <= 37) pen_.fg = PAL | (u32)(p - 30);
                else if (p >= 40 && p <= 47) pen_.bg = PAL | (u32)(p - 40);
                else if (p >= 90 && p <= 97) pen_.fg = PAL | (u32)(p - 90 + 8);
                else if (p >= 100 && p <= 107) pen_.bg = PAL | (u32)(p - 100 + 8);
                break;
        }
    }
}

void Screen::csiDispatch(u8 c) {
    if (inter_ == '$' && c == 'p') {                                // DECRQM: знаем ли режим
        int mode = param(0, 0);
        int v = 0;
        if (priv_ == '?') {
            switch (mode) {
                case 1: v = appCursor_ ? 1 : 2; break;
                case 7: v = autowrap_ ? 1 : 2; break;
                case 25: v = cursorOn_ ? 1 : 2; break;
                case 1049: case 47: case 1047: v = alt_ ? 1 : 2; break;
                case 2004: v = bracketed_ ? 1 : 2; break;
                case 2026: v = sync_ ? 1 : 2; break;
                default: v = 0; break;
            }
        }
        reply("\x1b["); if (priv_ == '?') reply("?"); replyNum(mode); reply(";"); replyNum(v); reply("$y");
        return;
    }
    if (inter_) return;                                             // DECSCUSR (" q") и прочее: курсор свой
    if (priv_ == '>' || priv_ == '=') {
        if (c == 'c' && priv_ == '>') reply("\x1b[>0;10;1c");      // DA2
        return;                                                     // XTVERSION, kitty и т.п. - молчим
    }
    if (priv_ == '?' && c != 'h' && c != 'l') return;               // CSI ? u (kitty) и подобные
    switch (c) {
        case '@': {
            int n = imin(param(0, 1), cols_ - cx_);
            Cell* r = scr_ + cy_ * cols_;
            moveCells(r + cx_ + n, r + cx_, cols_ - cx_ - n);
            clearCells(cy_, cx_, cx_ + n);
            break;
        }
        case 'A': cy_ = imax(cy_ < top_ ? 0 : top_, cy_ - param(0, 1)); wrapNext_ = false; break;
        case 'B': case 'e': cy_ = imin(cy_ > bot_ ? rows_ - 1 : bot_, cy_ + param(0, 1)); wrapNext_ = false; break;
        case 'C': case 'a': cx_ = imin(cols_ - 1, cx_ + param(0, 1)); wrapNext_ = false; break;
        case 'D': cx_ = imax(0, cx_ - param(0, 1)); wrapNext_ = false; break;
        case 'E': cy_ = imin(bot_, cy_ + param(0, 1)); cx_ = 0; wrapNext_ = false; break;
        case 'F': cy_ = imax(top_, cy_ - param(0, 1)); cx_ = 0; wrapNext_ = false; break;
        case 'G': case '`': cx_ = iclamp(param(0, 1) - 1, 0, cols_ - 1); wrapNext_ = false; break;
        case 'H': case 'f':
            cy_ = iclamp(param(0, 1) - 1, 0, rows_ - 1);
            cx_ = iclamp(param(1, 1) - 1, 0, cols_ - 1);
            wrapNext_ = false;
            break;
        case 'I': for (int k = param(0, 1); k > 0; --k) execute(0x09); break;
        case 'J': {
            int m = nparams_ ? params_[0] : 0;
            if (m == 0) { clearCells(cy_, cx_, cols_); for (int y = cy_ + 1; y < rows_; ++y) clearCells(y, 0, cols_); }
            else if (m == 1) { for (int y = 0; y < cy_; ++y) clearCells(y, 0, cols_); clearCells(cy_, 0, cx_ + 1); }
            else if (m == 2) { for (int y = 0; y < rows_; ++y) clearCells(y, 0, cols_); }
            else if (m == 3 && !alt_) {                             // стереть историю
                for (int i = 0; i < histCap_; ++i) { delete[] hist_[i]; hist_[i] = nullptr; }
                histN_ = 0; histHead_ = 0;
            }
            break;
        }
        case 'K': {
            int m = nparams_ ? params_[0] : 0;
            if (m == 0) clearCells(cy_, cx_, cols_);
            else if (m == 1) clearCells(cy_, 0, cx_ + 1);
            else clearCells(cy_, 0, cols_);
            break;
        }
        case 'L': case 'M': {
            if (cy_ < top_ || cy_ > bot_) break;
            int saveTop = top_;
            top_ = cy_;
            if (c == 'L') scrollDown(param(0, 1));
            else {
                // Удалённые строки посреди экрана в историю не идут.
                int n = imin(param(0, 1), bot_ - top_ + 1);
                moveCells(scr_ + top_ * cols_, scr_ + (top_ + n) * cols_, (bot_ - top_ + 1 - n) * cols_);
                for (int y = bot_ - n + 1; y <= bot_; ++y) clearCells(y, 0, cols_);
            }
            top_ = saveTop;
            cx_ = 0;
            wrapNext_ = false;
            break;
        }
        case 'P': {
            int n = imin(param(0, 1), cols_ - cx_);
            Cell* r = scr_ + cy_ * cols_;
            moveCells(r + cx_, r + cx_ + n, cols_ - cx_ - n);
            clearCells(cy_, cols_ - n, cols_);
            break;
        }
        case 'S': scrollUp(param(0, 1)); break;
        case 'T': scrollDown(param(0, 1)); break;
        case 'X': clearCells(cy_, cx_, cx_ + param(0, 1)); break;
        case 'Z': { int n = param(0, 1); while (n-- > 0 && cx_ > 0) cx_ = ((cx_ - 1) / 8) * 8; break; }
        case 'b': for (int k = imin(param(0, 1), 4096); k > 0; --k) put(lastCp_); break;
        case 'c': if (!nparams_ || params_[0] == 0) reply("\x1b[?62;22c"); break;   // DA1: VT220, цвет
        case 'd': cy_ = iclamp(param(0, 1) - 1, 0, rows_ - 1); wrapNext_ = false; break;
        case 'h': case 'l': for (int k = 0; k < imax(1, nparams_); ++k) setMode(k < nparams_ ? params_[k] : 0, c == 'h'); break;
        case 'm': sgr(); break;
        case 'n':
            if (param(0, 0) == 5) reply("\x1b[0n");
            else if (param(0, 0) == 6) { reply("\x1b["); replyNum(cy_ + 1); reply(";"); replyNum(cx_ + 1); reply("R"); }
            break;
        case 'r': {
            int t = param(0, 1) - 1, b = param(1, rows_) - 1;
            if (t < b && b < rows_) { top_ = t; bot_ = b; cx_ = 0; cy_ = 0; wrapNext_ = false; }
            break;
        }
        case 's': saved_.x = cx_; saved_.y = cy_; saved_.pen = pen_; break;
        case 'u': cx_ = saved_.x; cy_ = saved_.y; pen_ = saved_.pen; clampCursor(); wrapNext_ = false; break;
        case 't':
            if (param(0, 0) == 18) { reply("\x1b[8;"); replyNum(rows_); reply(";"); replyNum(cols_); reply("t"); }
            break;
        default: break;
    }
}

void Screen::oscDispatch() {
    osc_[oscLen_] = 0;
    int num = 0, i = 0;
    while (osc_[i] >= '0' && osc_[i] <= '9') num = num * 10 + (osc_[i++] - '0');
    if (osc_[i] != ';') return;
    const char* arg = osc_ + i + 1;
    if (num == 0 || num == 2) {
        int k = 0;
        while (arg[k] && k < (int)sizeof(title_) - 1) { title_[k] = arg[k]; ++k; }
        title_[k] = 0;
    } else if ((num == 10 || num == 11) && arg[0] == '?' && !arg[1]) {
        u32 rgb = num == 10 ? defFg_ : defBg_;
        static const char hx[] = "0123456789abcdef";
        char b[40] = "\x1b]1X;rgb:";
        b[3] = (char)('0' + num % 10);
        int k = 9;
        for (int sh = 16; sh >= 0; sh -= 8) {
            u8 v = (u8)(rgb >> sh);
            b[k++] = hx[v >> 4]; b[k++] = hx[v & 15]; b[k++] = hx[v >> 4]; b[k++] = hx[v & 15];
            if (sh) b[k++] = '/';
        }
        b[k++] = 0x1b; b[k++] = '\\'; b[k] = 0;
        reply(b);
    }
    else if (num == 52) {
        // 52;c;<base64>: положить в буфер обмена. Запрос "?" (прочитать буфер) не отдаём.
        const char* b64 = arg;
        while (*b64 && *b64 != ';') ++b64;
        if (*b64 != ';' || b64[1] == '?') return;
        ++b64;
        int cap = (int)(oscLen_ - (b64 - osc_)) * 3 / 4 + 4;
        delete[] clip_;
        clip_ = new char[cap];
        clipLen_ = -1;
        if (!clip_) return;
        u32 acc = 0; int bits = 0, n = 0;
        for (const char* s = b64; *s && n < cap; ++s) {
            char c = *s;
            int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
                  : c == '+' ? 62 : c == '/' ? 63 : -1;
            if (v < 0) continue;
            acc = (acc << 6) | (u32)v; bits += 6;
            if (bits >= 8) { bits -= 8; clip_[n++] = (char)((acc >> bits) & 0xFF); }
        }
        clipLen_ = n;
    }
    // 8 (ссылки), 4 (палитра) и прочее - пропускаем.
}

int Screen::takeClipboard(char* out, int cap) {
    if (clipLen_ < 0 || !clip_) return -1;
    int n = imin(cap, clipLen_);
    for (int i = 0; i < n; ++i) out[i] = clip_[i];
    delete[] clip_;
    clip_ = nullptr;
    clipLen_ = -1;
    return n;
}

void Screen::escDispatch(u8 c) {
    switch (c) {
        case '7': saved_.x = cx_; saved_.y = cy_; saved_.pen = pen_; saved_.decGraphics = decGraphics_; break;
        case '8': cx_ = saved_.x; cy_ = saved_.y; pen_ = saved_.pen; decGraphics_ = saved_.decGraphics; clampCursor(); wrapNext_ = false; break;
        case 'D': lineFeed(); break;
        case 'E': cx_ = 0; lineFeed(); break;
        case 'M':
            wrapNext_ = false;
            if (cy_ == top_) scrollDown(1);
            else if (cy_ > 0) --cy_;
            break;
        case 'c': {
            int c0 = cols_, r0 = rows_;
            pen_ = Cell();
            switchAlt(false, false);
            for (int i = 0; i < c0 * r0; ++i) main_[i] = Cell();
            cx_ = cy_ = 0; wrapNext_ = false; top_ = 0; bot_ = r0 - 1;
            cursorOn_ = true; autowrap_ = true; appCursor_ = false; bracketed_ = false;
            sync_ = false; insert_ = false; decGraphics_ = false;
            break;
        }
        default: break;                                             // ESC = / ESC > и прочее
    }
}

void Screen::feed(const char* data, int n) {
    for (int i = 0; i < n; ++i) {
        u8 b = (u8)data[i];
        // Управляющие символы работают посреди любой последовательности, кроме строк.
        if (st_ != OSC && st_ != OSC_ESC && st_ != STRING && st_ != STRING_ESC) {
            if (b == 0x1B) { st_ = ESC; utfLeft_ = 0; inter_ = 0; continue; }
            if (b < 0x20 || b == 0x7F) { if (b != 0x7F) execute(b); continue; }
        }
        switch (st_) {
            case GROUND: {
                if (utfLeft_) {
                    if ((b & 0xC0) == 0x80) {
                        utfCp_ = (utfCp_ << 6) | (b & 0x3F);
                        if (--utfLeft_ == 0) put(utfCp_);
                        continue;
                    }
                    utfLeft_ = 0;
                    put(0xFFFD);
                }
                if (b < 0x80) put(b);
                else if ((b & 0xE0) == 0xC0) { utfCp_ = b & 0x1F; utfLeft_ = 1; }
                else if ((b & 0xF0) == 0xE0) { utfCp_ = b & 0x0F; utfLeft_ = 2; }
                else if ((b & 0xF8) == 0xF0) { utfCp_ = b & 0x07; utfLeft_ = 3; }
                else put(0xFFFD);
                break;
            }
            case ESC:
                if (b == '[') {
                    st_ = CSI; nparams_ = 0; paramStarted_ = false; priv_ = 0; inter_ = 0;
                    for (int k = 0; k < MAX_PARAMS; ++k) { params_[k] = 0; colon_[k] = false; }
                } else if (b == ']') { st_ = OSC; oscLen_ = 0; }
                else if (b == 'P' || b == 'X' || b == '^' || b == '_') st_ = STRING;
                else if (b == '(' || b == ')' || b == '*' || b == '+') { st_ = ESC_CHARSET; inter_ = (char)b; }
                else if (b >= 0x20 && b <= 0x2F) inter_ = (char)b;      // ESC # 8 и подобные
                else { if (!inter_) escDispatch(b); inter_ = 0; st_ = GROUND; }
                break;
            case ESC_CHARSET:
                if (inter_ == '(') decGraphics_ = b == '0';
                inter_ = 0;
                st_ = GROUND;
                break;
            case CSI:
                if (b >= '0' && b <= '9') {
                    if (!paramStarted_) { nparams_ = nparams_ ? nparams_ : 1; paramStarted_ = true; }
                    int& v = params_[nparams_ - 1];
                    if (v < 100000) v = v * 10 + (b - '0');
                } else if (b == ';' || b == ':') {
                    if (!paramStarted_ && nparams_ == 0) nparams_ = 1;      // пустой первый
                    if (nparams_ < MAX_PARAMS) { colon_[nparams_] = b == ':'; ++nparams_; }
                    paramStarted_ = true;
                } else if (b >= 0x3C && b <= 0x3F) priv_ = (char)b;
                else if (b >= 0x20 && b <= 0x2F) inter_ = (char)b;
                else if (b >= 0x40 && b <= 0x7E) { csiDispatch(b); st_ = GROUND; }
                break;
            case OSC:
                if (b == 0x07) { oscDispatch(); st_ = GROUND; }
                else if (b == 0x1B) st_ = OSC_ESC;
                else if (oscLen_ < OSC_CAP - 1) osc_[oscLen_++] = (char)b;
                break;
            case OSC_ESC:
                oscDispatch();
                st_ = GROUND;
                if (b != '\\') { st_ = ESC; --i; }                   // не ST: это начало новой
                break;
            case STRING:
                if (b == 0x07) st_ = GROUND;
                else if (b == 0x1B) st_ = STRING_ESC;
                break;
            case STRING_ESC:
                st_ = b == '\\' ? GROUND : STRING;
                break;
        }
    }
    ++version_;
}

// ---- клавиши ----

int encodeKey(Key key, u32 cp, u8 mods, bool appCursor, char* out) {
    int n = 0;
    int m = 1 + ((mods & M_SHIFT) ? 1 : 0) + ((mods & M_ALT) ? 2 : 0) + ((mods & M_CTRL) ? 4 : 0);
    auto csi = [&](const char* body) { out[n++] = 0x1b; out[n++] = '['; while (*body) out[n++] = *body++; };
    auto withMods = [&](char final, int code) {
        out[n++] = 0x1b; out[n++] = '[';
        if (code) n += putNum(out + n, code);
        else out[n++] = '1';
        out[n++] = ';';
        n += putNum(out + n, m);
        out[n++] = final;
    };
    auto cursorKey = [&](char final) {
        if (m > 1) { withMods(final, 0); return; }
        out[n++] = 0x1b; out[n++] = appCursor ? 'O' : '['; out[n++] = final;
    };
    auto tilde = [&](int code) {
        out[n++] = 0x1b; out[n++] = '[';
        n += putNum(out + n, code);
        if (m > 1) { out[n++] = ';'; n += putNum(out + n, m); }
        out[n++] = '~';
    };
    switch (key) {
        case K_UP: cursorKey('A'); return n;
        case K_DOWN: cursorKey('B'); return n;
        case K_RIGHT: cursorKey('C'); return n;
        case K_LEFT: cursorKey('D'); return n;
        case K_HOME: cursorKey('H'); return n;
        case K_END: cursorKey('F'); return n;
        case K_INS: tilde(2); return n;
        case K_DEL: tilde(3); return n;
        case K_PGUP: tilde(5); return n;
        case K_PGDN: tilde(6); return n;
        case K_F1: case K_F2: case K_F3: case K_F4: {
            char f = (char)('P' + (key - K_F1));
            if (m > 1) withMods(f, 0);
            else { out[n++] = 0x1b; out[n++] = 'O'; out[n++] = f; }
            return n;
        }
        case K_F5: tilde(15); return n;
        case K_F6: tilde(17); return n;
        case K_F7: tilde(18); return n;
        case K_F8: tilde(19); return n;
        case K_F9: tilde(20); return n;
        case K_F10: tilde(21); return n;
        case K_F11: tilde(23); return n;
        case K_F12: tilde(24); return n;
        case K_ENTER:
            // Shift/Alt+Enter - перевод строки внутри ввода (Claude Code понимает ESC CR).
            if (mods & (M_SHIFT | M_ALT)) out[n++] = 0x1b;
            out[n++] = '\r';
            return n;
        case K_TAB:
            if (mods & M_SHIFT) { csi("Z"); return n; }
            out[n++] = '\t';
            return n;
        case K_BACKSPACE:
            if (mods & M_ALT) out[n++] = 0x1b;
            out[n++] = (mods & M_CTRL) ? 0x08 : 0x7F;
            return n;
        case K_ESC: out[n++] = 0x1b; return n;
        case K_NONE: break;
    }
    if (!cp) return 0;
    if (mods & M_ALT) out[n++] = 0x1b;
    if (mods & M_CTRL) {
        u32 c = cp;
        if (c >= 'a' && c <= 'z') c -= 32;
        if (c >= '@' && c <= '_') { out[n++] = (char)(c - '@'); return n; }
        if (c == ' ' || c == '2') { out[n++] = 0; return n; }
        if (c == '/') { out[n++] = 0x1f; return n; }
        if (c == '?') { out[n++] = 0x7f; return n; }
    }
    if (cp < 0x80) out[n++] = (char)cp;
    else if (cp < 0x800) { out[n++] = (char)(0xC0 | (cp >> 6)); out[n++] = (char)(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) {
        out[n++] = (char)(0xE0 | (cp >> 12)); out[n++] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[n++] = (char)(0x80 | (cp & 0x3F));
    } else {
        out[n++] = (char)(0xF0 | (cp >> 18)); out[n++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[n++] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[n++] = (char)(0x80 | (cp & 0x3F));
    }
    return n;
}
}
