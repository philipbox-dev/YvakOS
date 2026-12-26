// ЫвакОС - эмулятор терминала: текст, курсор, стирание, цвета, широкие символы, история,
// второй экран, ответы на запросы и клавиши.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include "apps/vt.hpp"

using namespace yvak;
using namespace yvak::vt;

static void feed(Screen& s, const char* t) { s.feed(t, (int)strlen(t)); }

// Строка экрана текстом (только ASCII), без хвостовых пробелов.
static std::string rowText(const Screen& s, int y) {
    std::string r;
    const Cell* c = s.row(y);
    for (int x = 0; x < s.cols(); ++x) r += c[x].cp < 0x80 && c[x].cp ? (char)c[x].cp : '?';
    while (!r.empty() && r.back() == ' ') r.pop_back();
    return r;
}

static std::string takeReply(Screen& s) {
    char b[256];
    int n = s.takeReply(b, sizeof(b));
    return std::string(b, n);
}

static void plainTextAndNewline() {
    Screen s; assert(s.init(10, 4));
    feed(s, "ab\r\ncd");
    assert(rowText(s, 0) == "ab" && rowText(s, 1) == "cd");
    assert(s.cursorX() == 2 && s.cursorY() == 1);
}

static void lineFeedKeepsColumn() {
    Screen s; s.init(10, 4);
    feed(s, "ab\ncd");                 // без CR: LF только вниз
    assert(rowText(s, 1) == "  cd");
}

static void autowrapAtLastColumn() {
    Screen s; s.init(4, 3);
    feed(s, "abcd");
    assert(s.cursorX() == 3 && s.cursorY() == 0);   // перенос ещё не сделан
    feed(s, "e");
    assert(rowText(s, 0) == "abcd" && rowText(s, 1) == "e");
}

static void cursorPositionAndErase() {
    Screen s; s.init(10, 4);
    feed(s, "0123456789\x1b[1;5H\x1b[K");
    assert(rowText(s, 0) == "0123");
    feed(s, "\x1b[2;1Hxyz\x1b[2J");
    for (int y = 0; y < 4; ++y) assert(rowText(s, y).empty());
}

static void inkStyleRedraw() {
    // Ink перерисовывает хвост: стереть строку, вверх, стереть, в начало.
    Screen s; s.init(20, 5);
    feed(s, "line1\r\nline2\r\nline3");
    feed(s, "\x1b[2K\x1b[1A\x1b[2K\x1b[G" "new2\r\nnew3");
    assert(rowText(s, 0) == "line1" && rowText(s, 1) == "new2" && rowText(s, 2) == "new3");
}

static void sgrColors() {
    Screen s; s.init(10, 2);
    feed(s, "\x1b[1;31ma\x1b[38;5;200mb\x1b[38;2;1;2;3mc\x1b[38:2::4:5:6md\x1b[48;5;17;39me\x1b[0mf");
    const Cell* r = s.row(0);
    assert(r[0].fg == (PAL | 1) && (r[0].attr & A_BOLD));
    assert(r[1].fg == (PAL | 200));
    assert(r[2].fg == (RGB | 0x010203));
    assert(r[3].fg == (RGB | 0x040506));
    assert(r[4].bg == (PAL | 17) && r[4].fg == COLOR_DEFAULT);
    assert(r[5].fg == COLOR_DEFAULT && r[5].bg == COLOR_DEFAULT && r[5].attr == 0);
}

static void brightAndInverse() {
    Screen s; s.init(10, 2);
    feed(s, "\x1b[92;7mx\x1b[27my");
    assert(s.row(0)[0].fg == (PAL | 10) && (s.row(0)[0].attr & A_INVERSE));
    assert(!(s.row(0)[1].attr & A_INVERSE));
}

static void utf8AndWideChars() {
    Screen s; s.init(10, 2);
    feed(s, "\xd0\x96\xe4\xb8\xad!");          // Ж, иероглиф (широкий), !
    const Cell* r = s.row(0);
    assert(r[0].cp == 0x416);
    assert(r[1].cp == 0x4E2D && (r[1].attr & A_WIDE));
    assert(r[2].attr & A_WIDE_TAIL);
    assert(r[3].cp == '!');
    assert(s.cursorX() == 4);
}

static void wideCharWrapsWhenNoRoom() {
    Screen s; s.init(3, 2);
    feed(s, "ab\xe4\xb8\xad");
    assert(rowText(s, 0) == "ab");
    assert(s.row(1)[0].cp == 0x4E2D);
}

static void scrollPushesHistory() {
    Screen s; s.init(5, 2, 10);
    feed(s, "one\r\ntwo\r\nthree");
    assert(s.historyCount() == 1);
    int len; const Cell* h = s.historyRow(0, len);
    assert(len == 3 && h[0].cp == 'o');
    assert(rowText(s, 0) == "two" && rowText(s, 1) == "three");
}

static void historyRingDropsOldest() {
    Screen s; s.init(5, 2, 3);
    for (int i = 0; i < 10; ++i) { char b[16]; snprintf(b, sizeof(b), "%d\r\n", i); feed(s, b); }
    assert(s.historyCount() == 3);
    int len; const Cell* h = s.historyRow(2, len);
    assert(len == 1 && h[0].cp == '8');
}

static void altScreenRestoresMain() {
    Screen s; s.init(10, 3, 10);
    feed(s, "keep\x1b[?1049h");
    assert(s.altScreen() && rowText(s, 0).empty());
    feed(s, "full\r\nscreen\r\napp\r\nmore");     // прокрутка второго экрана - не в историю
    assert(s.historyCount() == 0);
    feed(s, "\x1b[?1049l");
    assert(!s.altScreen() && rowText(s, 0) == "keep" && s.cursorX() == 4);
}

static void scrollRegionAndReverseIndex() {
    Screen s; s.init(5, 4, 10);
    feed(s, "a\r\nb\r\nc\r\nd");
    feed(s, "\x1b[2;3r\x1b[2;1H\x1bM");          // RI на верху области: сдвиг вниз внутри неё
    assert(rowText(s, 0) == "a" && rowText(s, 1).empty() && rowText(s, 2) == "b" && rowText(s, 3) == "d");
    assert(s.historyCount() == 0);
}

static void insertDeleteChars() {
    Screen s; s.init(8, 2);
    feed(s, "abcdef\x1b[1;2H\x1b[2@");
    assert(rowText(s, 0) == "a  bcdef");
    feed(s, "\x1b[3P");
    assert(rowText(s, 0) == "acdef");
}

static void insertDeleteLines() {
    Screen s; s.init(5, 4);
    feed(s, "1\r\n2\r\n3\r\n4\x1b[2;1H\x1b[L");
    assert(rowText(s, 0) == "1" && rowText(s, 1).empty() && rowText(s, 2) == "2" && rowText(s, 3) == "3");
    feed(s, "\x1b[M");
    assert(rowText(s, 1) == "2" && rowText(s, 3).empty());
}

static void repliesToQueries() {
    Screen s; s.init(10, 5);
    feed(s, "\x1b[3;4H\x1b[6n");
    assert(takeReply(s) == "\x1b[3;4R");
    feed(s, "\x1b[c");
    assert(takeReply(s) == "\x1b[?62;22c");
    feed(s, "\x1b[>c");
    assert(takeReply(s) == "\x1b[>0;10;1c");
    feed(s, "\x1b[?2026$p");
    assert(takeReply(s) == "\x1b[?2026;2$y");
    feed(s, "\x1b[?u");                           // запрос kitty: молчим, ответит DA1
    assert(takeReply(s).empty());
}

static void oscTitleAndColorQuery() {
    Screen s; s.init(10, 2);
    s.setDefaultColors(0xFFFFFF, 0x102030);
    feed(s, "\x1b]0;Claude Code\x07");
    assert(!strcmp(s.title(), "Claude Code"));
    feed(s, "\x1b]11;?\x1b\\");
    assert(takeReply(s) == "\x1b]11;rgb:1010/2020/3030\x1b\\");
    feed(s, "\x1b]8;;http://x\x1b\\link\x1b]8;;\x1b\\");   // ссылки: текст остаётся
    assert(rowText(s, 0) == "link");
}

static void osc52SetsClipboard() {
    Screen s; s.init(10, 2);
    char b[64];
    assert(s.takeClipboard(b, sizeof(b)) == -1);
    feed(s, "\x1b]52;c;aHR0cHM6Ly9jbGF1ZGUuYWk=\x07");     // https://claude.ai
    int n = s.takeClipboard(b, sizeof(b));
    assert(n == 17 && std::string(b, n) == "https://claude.ai");
    assert(s.takeClipboard(b, sizeof(b)) == -1);              // один раз
    feed(s, "\x1b]52;c;?\x07");                                // чтение буфера не отдаём
    assert(s.takeClipboard(b, sizeof(b)) == -1);
}

static void modesTracked() {
    Screen s; s.init(10, 2);
    feed(s, "\x1b[?25l\x1b[?2004h\x1b[?1h\x1b[?2026h");
    assert(!s.cursorVisible() && s.bracketedPaste() && s.appCursorKeys() && s.synchronized());
    feed(s, "\x1b[?25h\x1b[?2004l\x1b[?1l\x1b[?2026l");
    assert(s.cursorVisible() && !s.bracketedPaste() && !s.appCursorKeys() && !s.synchronized());
}

static void splitSequencesAcrossFeeds() {
    Screen s; s.init(10, 2);
    feed(s, "\x1b[3");
    feed(s, "1mA\xd0");
    feed(s, "\x96");
    assert(s.row(0)[0].fg == (PAL | 1) && s.row(0)[1].cp == 0x416);
}

static void decGraphicsLines() {
    Screen s; s.init(10, 2);
    feed(s, "\x1b(0lqk\x1b(Bq");
    assert(s.row(0)[0].cp == 0x250C && s.row(0)[1].cp == 0x2500 && s.row(0)[2].cp == 0x2510 && s.row(0)[3].cp == 'q');
}

static void escIntermediateIgnored() {
    Screen s; s.init(10, 2);
    feed(s, "ab\x1b" "7\x1b[2;5H\x1b#8");          // ESC # 8 - не восстановление курсора
    assert(s.cursorX() == 4 && s.cursorY() == 1);
}

static void resizeKeepsCursorLine() {
    Screen s; s.init(10, 6, 10);
    feed(s, "1\r\n2\r\n3\r\n4\r\n5");
    s.resize(8, 3);
    assert(rowText(s, 2) == "5" && s.cursorY() == 2 && s.historyCount() == 2);
}

static void keys() {
    char b[16]; int n;
    n = encodeKey(K_UP, 0, 0, false, b);  assert(std::string(b, n) == "\x1b[A");
    n = encodeKey(K_UP, 0, 0, true, b);   assert(std::string(b, n) == "\x1bOA");
    n = encodeKey(K_RIGHT, 0, M_CTRL, false, b); assert(std::string(b, n) == "\x1b[1;5C");
    n = encodeKey(K_DEL, 0, 0, false, b); assert(std::string(b, n) == "\x1b[3~");
    n = encodeKey(K_PGUP, 0, M_SHIFT, false, b); assert(std::string(b, n) == "\x1b[5;2~");
    n = encodeKey(K_F1, 0, 0, false, b);  assert(std::string(b, n) == "\x1bOP");
    n = encodeKey(K_F5, 0, 0, false, b);  assert(std::string(b, n) == "\x1b[15~");
    n = encodeKey(K_ENTER, 0, 0, false, b); assert(std::string(b, n) == "\r");
    n = encodeKey(K_ENTER, 0, M_SHIFT, false, b); assert(std::string(b, n) == "\x1b\r");
    n = encodeKey(K_TAB, 0, M_SHIFT, false, b); assert(std::string(b, n) == "\x1b[Z");
    n = encodeKey(K_BACKSPACE, 0, 0, false, b); assert(std::string(b, n) == "\x7f");
    n = encodeKey(K_NONE, 'c', M_CTRL, false, b); assert(n == 1 && b[0] == 3);
    n = encodeKey(K_NONE, 'x', M_ALT, false, b); assert(std::string(b, n) == "\x1bx");
    n = encodeKey(K_NONE, 0x416, 0, false, b); assert(std::string(b, n) == "\xd0\x96");
}

static void widths() {
    assert(charWidth('a') == 1);
    assert(charWidth(0x416) == 1);
    assert(charWidth(0x4E2D) == 2);
    assert(charWidth(0x1F600) == 2);
    assert(charWidth(0x301) == 0);
    assert(charWidth(0x23FA) == 1);     // кружок Claude Code - узкий
}

static void palette() {
    assert(paletteRgb(1) == 0xCD3131);
    assert(paletteRgb(16) == 0x000000 && paletteRgb(231) == 0xFFFFFF);
    assert(paletteRgb(232) == 0x080808);
}

int main() {
    plainTextAndNewline();
    lineFeedKeepsColumn();
    autowrapAtLastColumn();
    cursorPositionAndErase();
    inkStyleRedraw();
    sgrColors();
    brightAndInverse();
    utf8AndWideChars();
    wideCharWrapsWhenNoRoom();
    scrollPushesHistory();
    historyRingDropsOldest();
    altScreenRestoresMain();
    scrollRegionAndReverseIndex();
    insertDeleteChars();
    insertDeleteLines();
    repliesToQueries();
    oscTitleAndColorQuery();
    osc52SetsClipboard();
    modesTracked();
    splitSequencesAcrossFeeds();
    decGraphicsLines();
    escIntermediateIgnored();
    resizeKeepsCursorLine();
    keys();
    widths();
    palette();
    std::puts("test_vt: ok");
    return 0;
}
