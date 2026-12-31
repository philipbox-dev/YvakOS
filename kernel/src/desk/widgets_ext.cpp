// ЫвакОС - новые виджеты. Первая половина подсмотрена у Плазмы, вторая своя:
// отрывной календарь, помидор, Луна, поговорка, Жизнь и обратный отсчёт.
#include "applist.hpp"
#include "fileutil.hpp"
#include "now_playing.hpp"
#include "player.hpp"
#include "widgets_ext.hpp"
#include "weather.hpp"
#include "edition.hpp"
#include "custom_widget.hpp"
#include "../drivers/hwinfo.hpp"
#include "../drivers/rtc.hpp"
#include "../mem/pmm.hpp"
#include "../net/net.hpp"
#include "../sched/sched.hpp"
#include "../lib/string.h"
#include "../mem/meminfo.hpp"

namespace yvak::desk {
namespace {
void numText(int v, char* out) {
    char t[12]; int k = 0, n = 0;
    if (v < 0) { out[n++] = '-'; v = -v; }
    do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (k) out[n++] = t[--k];
    out[n] = 0;
}
void two(int v, char* o) { o[0] = (char)('0' + v / 10 % 10); o[1] = (char)('0' + v % 10); o[2] = 0; }
void hhmmss(int sec, char* o) {
    two(sec / 3600, o); o[2] = ':'; two(sec / 60 % 60, o + 3); o[5] = ':'; two(sec % 60, o + 6);
}
void cat(char* d, const char* s, int cap) {
    int i = 0; while (d[i] && i < cap - 1) ++i;
    for (; *s && i < cap - 1; ++s) d[i++] = *s;
    d[i] = 0;
}
u64 nowSec() { return wm::nowMs() / 1000; }

void headline(Painter& p, Rect r, const char* s) {
    p.textIn(Rect(r.x + 16, r.y + 8, r.w - 56, 26), s, fonts().bold, theme().textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
}

// Плоская кнопка виджета: рамка и тень те же, что у остальной системы.
void cellBtn(Painter& p, Rect r, const char* s, const Face* f, Color bg, Color fg) {
    const Theme& t = theme();
    p.fillRound(r.offset(2, 2), RADIUS_S, t.hardShadow);
    p.fillRound(r, RADIUS_S, bg);
    p.strokeRound(r, RADIUS_S, 2, t.ink);
    p.textIn(r, s, f, fg, AL_CENTER | AL_VCENTER);
}

// --- Бинарные часы ---------------------------------------------------------
void binaryPaint(Painter& p, Rect r, void*) {
    const Theme& t = theme();
    rtc::DateTime d = rtc::local();
    int v[6] = { d.hour / 10, d.hour % 10, d.minute / 10, d.minute % 10, d.second / 10, d.second % 10 };
    constexpr int ROWS = 4, COLS = 6;
    int area = imin((r.w - 32) / COLS, (r.h - 52) / ROWS);
    int s = imax(8, area - 6);
    int x0 = r.x + (r.w - COLS * (s + 6)) / 2, y0 = r.y + 40;
    for (int c = 0; c < COLS; ++c)
        for (int b = 0; b < ROWS; ++b) {
            Rect cell(x0 + c * (s + 6), y0 + (ROWS - 1 - b) * (s + 6), s, s);
            bool on = v[c] >> b & 1;
            p.fillRound(cell, 3, on ? t.accent : t.hover);
            p.strokeRound(cell, 3, 1.5f, t.ink);
        }
}

// --- Калькулятор -----------------------------------------------------------
struct Calc { i64 acc, cur; char op; bool fresh; };
const char* const CALC_KEYS = "C/*-789+456=1230";

void calcPress(Calc& c, char k) {
    if (k >= '0' && k <= '9') {
        if (c.fresh) { c.cur = 0; c.fresh = false; }
        if (c.cur < 100000000000000LL) c.cur = c.cur * 10 + (k - '0');
        return;
    }
    if (k == 'C') { c = Calc{ 0, 0, 0, false }; return; }
    i64 b = c.cur;
    switch (c.op) {
        case '+': c.acc += b; break;
        case '-': c.acc -= b; break;
        case '*': c.acc *= b; break;
        case '/': c.acc = b ? c.acc / b : 0; break;
        default:  c.acc = b;
    }
    c.cur = c.acc;
    c.op = k == '=' ? 0 : k;
    c.fresh = true;
}

Rect calcKey(Rect r, int i) {
    int cw = (r.w - 24) / 4, y0 = r.y + 76, ch = (r.bottom() - 10 - y0) / 4;
    return Rect(r.x + 12 + (i % 4) * cw, y0 + (i / 4) * ch, cw - 6, ch - 6);
}

void calcPaint(Painter& p, Rect r, void* st) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    Calc& c = *(Calc*)st;
    Rect scr(r.x + 12, r.y + 36, r.w - 28, 34);
    p.fillRound(scr, RADIUS_S, t.window);
    p.strokeRound(scr, RADIUS_S, 2, t.ink);
    char b[24]; i64 v = c.cur;
    bool neg = v < 0; if (neg) v = -v;
    char tmp[24]; int k = 0, n = 0;
    do { tmp[k++] = (char)('0' + (int)(v % 10)); v /= 10; } while (v && k < 22);
    if (neg) b[n++] = '-';
    while (k) b[n++] = tmp[--k];
    b[n] = 0;
    p.textIn(scr.inset(10, 0), b, F.sub, t.text, AL_RIGHT | AL_VCENTER);
    for (int i = 0; i < 16; ++i) {
        char s[2] = { CALC_KEYS[i], 0 };
        bool num = s[0] >= '0' && s[0] <= '9';
        cellBtn(p, calcKey(r, i), s, F.bold, num ? t.card : t.accent, num ? t.text : t.onAccent);
    }
}

bool calcClick(Rect r, int x, int y, void* st) {
    for (int i = 0; i < 16; ++i)
        if (calcKey(r, i).contains(x, y)) { calcPress(*(Calc*)st, CALC_KEYS[i]); return true; }
    return y > r.y + 34;
}

// --- Пятнашки --------------------------------------------------------------
struct Puzzle { u8 cell[16]; int moves; };

bool puzzleSolved(const Puzzle& g) {
    for (int i = 0; i < 15; ++i) if (g.cell[i] != i + 1) return false;
    return true;
}

// Перемешиваем ходами, а не случайной раскладкой: половина раскладок нерешаема.
void puzzleInit(void* st) {
    Puzzle& g = *(Puzzle*)st;
    for (int i = 0; i < 16; ++i) g.cell[i] = (u8)((i + 1) % 16);
    u32 s = (u32)wm::nowMs() * 2654435761u + 1;
    int hole = 15;
    for (int i = 0; i < 400; ++i) {
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        static const int D[4] = { -1, 1, -4, 4 };
        int d = D[s & 3], to = hole + d;
        if (to < 0 || to > 15 || (d == -1 && hole % 4 == 0) || (d == 1 && hole % 4 == 3)) continue;
        g.cell[hole] = g.cell[to]; g.cell[to] = 0; hole = to;
    }
    g.moves = 0;
}

Rect puzzleCell(Rect r, int i) {
    int s = imin((r.w - 20) / 4, (r.h - 44) / 4);
    int x0 = r.x + (r.w - s * 4) / 2, y0 = r.y + 36;
    return Rect(x0 + (i % 4) * s, y0 + (i / 4) * s, s - 4, s - 4);
}

void puzzlePaint(Painter& p, Rect r, void* st) {
    const Theme& t = theme();
    Puzzle& g = *(Puzzle*)st;
    char hd[32]; numText(g.moves, hd);
    cat(hd, puzzleSolved(g) ? " - собрано!" : " ходов", sizeof(hd));
    headline(p, r, hd);
    for (int i = 0; i < 16; ++i) {
        if (!g.cell[i]) continue;
        char s[4]; numText(g.cell[i], s);
        cellBtn(p, puzzleCell(r, i), s, fonts().sub, g.cell[i] == i + 1 ? mix(t.card, t.accent, 80) : t.card, t.text);
    }
}

bool puzzleClick(Rect r, int x, int y, void* st) {
    Puzzle& g = *(Puzzle*)st;
    int hole = 0;
    for (int i = 0; i < 16; ++i) if (!g.cell[i]) hole = i;
    for (int i = 0; i < 16; ++i) {
        if (!puzzleCell(r, i).contains(x, y)) continue;
        bool nextTo = (i / 4 == hole / 4 && (i - hole == 1 || hole - i == 1)) || i - hole == 4 || hole - i == 4;
        if (nextTo) { g.cell[hole] = g.cell[i]; g.cell[i] = 0; ++g.moves; }
        else if (puzzleSolved(g)) puzzleInit(st);
        return true;
    }
    return false;
}

// --- Нечёткие часы ---------------------------------------------------------
void fuzzyPaint(Painter& p, Rect r, void*) {
    const Theme& t = theme();
    static const char* const H[12] = { "двенадцать", "час", "два", "три", "четыре", "пять", "шесть", "семь", "восемь", "девять", "десять", "одиннадцать" };
    static const char* const G[12] = { "первого", "второго", "третьего", "четвёртого", "пятого", "шестого", "седьмого", "восьмого", "девятого", "десятого", "одиннадцатого", "двенадцатого" };
    static const char* const PAST[6] = { "", "пять минут ", "десять минут ", "четверть ", "двадцать минут ", "двадцать пять минут " };
    static const char* const LEFT[6] = { "", "без двадцати пяти ", "без двадцати ", "без четверти ", "без десяти ", "без пяти " };
    rtc::DateTime d = rtc::local();
    int m = (d.minute + 2) / 5 * 5, h = d.hour % 12;
    if (m == 60) { m = 0; h = (h + 1) % 12; }
    char s[64] = {};
    if (m == 0) { cat(s, H[h], 64); cat(s, " ровно", 64); }
    else if (m == 30) { cat(s, "половина ", 64); cat(s, G[h], 64); }
    else if (m < 30) { cat(s, PAST[m / 5], 64); cat(s, G[h], 64); }
    else { cat(s, LEFT[(m - 30) / 5], 64); cat(s, H[(h + 1) % 12], 64); }
    p.textWrap(Rect(r.x + 18, r.y + 22, r.w - 36, r.h - 34), s, font(26, BOLD), t.text, 34);
}

// --- Таймер ----------------------------------------------------------------
struct Timer { int left; bool run; u64 last; };
void timerInit(void* st) { ((Timer*)st)->left = 300; }

void timerTick(void* st) {
    Timer& s = *(Timer*)st;
    u64 n = nowSec();
    if (s.run && n != s.last && s.left > 0) {
        s.left -= (int)(n - s.last);
        if (s.left <= 0) { s.left = 0; s.run = false; notify("Таймер", "Время вышло.", "clock", N_OK); }
    }
    s.last = n;
}

Rect timerBtn(Rect r, int i) { int w = (r.w - 36) / 3; return Rect(r.x + 12 + i * (w + 6), r.bottom() - 46, w, 34); }

void timerPaint(Painter& p, Rect r, void* st) {
    const Theme& t = theme();
    Timer& s = *(Timer*)st;
    char b[12]; hhmmss(s.left, b);
    p.textIn(Rect(r.x, r.y + 30, r.w, r.h - 82), b, font(44, BOLD), s.left || s.run ? t.text : t.danger, AL_CENTER | AL_VCENTER);
    cellBtn(p, timerBtn(r, 0), "+1", fonts().bold, t.card, t.text);
    cellBtn(p, timerBtn(r, 1), s.run ? "Пауза" : "Пуск", fonts().bold, t.accent, t.onAccent);
    cellBtn(p, timerBtn(r, 2), "Сброс", fonts().bold, t.card, t.text);
}

bool timerClick(Rect r, int x, int y, void* st) {
    Timer& s = *(Timer*)st;
    if (timerBtn(r, 0).contains(x, y)) { s.left += 60; return true; }
    if (timerBtn(r, 1).contains(x, y)) { if (s.left) s.run = !s.run; return true; }
    if (timerBtn(r, 2).contains(x, y)) { s.left = 300; s.run = false; return true; }
    return false;
}

// --- Графики ---------------------------------------------------------------
constexpr int HIST = 60;
struct Graph { u8 v[HIST]; u8 v2[HIST]; u64 ticks[64]; u64 total; u64 rx, tx; u32 rate; };

void push(u8* h, int val) { for (int i = 1; i < HIST; ++i) h[i - 1] = h[i]; h[HIST - 1] = (u8)iclamp(val, 0, 100); }

// Заливка под кривой, как у монитора Плазмы, только с жёсткой линией сверху.
void chart(Painter& p, Rect a, const u8* h, Color fill, Color line) {
    for (int i = 0; i + 1 < HIST; ++i) {
        int x0 = a.x + i * a.w / (HIST - 1), x1 = a.x + (i + 1) * a.w / (HIST - 1);
        int y0 = a.bottom() - h[i] * a.h / 100, y1 = a.bottom() - h[i + 1] * a.h / 100;
        float q[8] = { (float)x0, (float)y0, (float)x1, (float)y1, (float)x1, (float)a.bottom(), (float)x0, (float)a.bottom() };
        p.polygon(q, 4, fill);
        p.line((float)x0, (float)y0, (float)x1, (float)y1, 2, line);
    }
}

void chartBox(Painter& p, Rect r, const char* left, const char* right) {
    const Theme& t = theme();
    p.textIn(Rect(r.x + 16, r.y + 8, r.w - 60, 26), left, fonts().bold, t.textDim, AL_LEFT | AL_VCENTER);
    p.textIn(Rect(r.x + 16, r.y + 8, r.w - 48, 26), right, fonts().bold, t.text, AL_RIGHT | AL_VCENTER);
    Rect a(r.x + 14, r.y + 40, r.w - 28, r.h - 54);
    p.fillRound(a, RADIUS_S, t.window);
    p.strokeRound(a, RADIUS_S, 1.5f, t.inkSoft);
}

Rect chartArea(Rect r) { return Rect(r.x + 16, r.y + 44, r.w - 32, r.h - 62); }

void cpuTick(void* st) { push(((Graph*)st)->v, hw::loadNow()); }

void cpuPaint(Painter& p, Rect r, void* st) {
    Graph& g = *(Graph*)st;
    const Theme& t = theme();
    char b[12]; numText(g.v[HIST - 1], b); cat(b, " %", 12);
    chartBox(p, r, "Процессор", b);
    chart(p, chartArea(r), g.v, withAlpha(t.accent, 110), t.accent);
}

void memTick(void* st) {
    push(((Graph*)st)->v, meminfo::usedPct());
}

void memPaint(Painter& p, Rect r, void* st) {
    Graph& g = *(Graph*)st;
    const Theme& t = theme();
    char b[32]; sizeText(meminfo::used(), b);
    chartBox(p, r, "Память", b);
    chart(p, chartArea(r), g.v, withAlpha(t.info, 110), t.info);
}

// 100% шкалы - 1 МиБ/с: дома больше по этому адаптеру и не бывает.
void netTick(void* st) {
    Graph& g = *(Graph*)st;
    u64 rx = 0, tx = 0;
    for (int i = 0; i < net::ifCount(); ++i) { rx += net::ifAt(i)->rxBytes; tx += net::ifAt(i)->txBytes; }
    u64 dr = g.rx ? rx - g.rx : 0, dt = g.tx ? tx - g.tx : 0;
    g.rx = rx; g.tx = tx;
    g.rate = (u32)dr;
    constexpr u32 STEP = 1024 * 1024 / 100;
    push(g.v, (int)(dr / STEP));
    push(g.v2, (int)(dt / STEP));
}

void netPaint(Painter& p, Rect r, void* st) {
    Graph& g = *(Graph*)st;
    const Theme& t = theme();
    char a[24], b[48];
    sizeText(g.rate, a); b[0] = 0; cat(b, a, 48); cat(b, "/с", 48);
    chartBox(p, r, "Сеть", b);
    chart(p, chartArea(r), g.v, withAlpha(t.success, 110), t.success);
    chart(p, chartArea(r), g.v2, withAlpha(t.warning, 80), t.warning);
}

// --- Диск ------------------------------------------------------------------
void diskPaint(Painter& p, Rect r, void*) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    headline(p, r, "Диск");
    const fs::Stats& s = diskStats();
    u64 cap = s.persistCap ? s.persistCap : 1;
    int pct = (int)(s.persistBytes * 100 / cap);
    char a[24], b[24], l[64];
    sizeText(s.persistBytes, a); sizeText(s.persistCap, b);
    l[0] = 0; cat(l, a, 64); cat(l, " из ", 64); cat(l, b, 64);
    p.text(r.x + 18, r.y + 42, l, F.small, t.text);
    Rect bar(r.x + 18, r.y + 66, r.w - 36, 16);
    p.fillRound(bar, 8, t.hover);
    int fw = bar.w * iclamp(pct, 0, 100) / 100;
    if (fw) p.fillRound(Rect(bar.x, bar.y, imax(fw, 16), bar.h), 8, pct > 90 ? t.danger : t.accent);
    p.strokeRound(bar, 8, 1.5f, t.ink);
    numText((int)s.files, a); l[0] = 0; cat(l, a, 64); cat(l, " файлов", 64);
    p.text(r.x + 18, r.y + 92, l, F.caption, t.textDim);
}

// --- Быстрый запуск --------------------------------------------------------
constexpr int QL = 8;
Rect qlCell(Rect r, int i) {
    int s = imin((r.w - 16) / 4, (r.h - 44) / 2);
    return Rect(r.x + 8 + (i % 4) * ((r.w - 16) / 4), r.y + 38 + (i / 4) * s, s, s);
}

void quickPaint(Painter& p, Rect r, void*) {
    headline(p, r, "Быстрый запуск");
    for (int i = 0; i < pinnedCount() && i < QL; ++i) {
        const AppInfo* a = findApp(pinnedAt(i));
        if (!a) continue;
        Rect c = qlCell(r, i);
        p.icon(a->icon, 32, c.x + (c.w - 32) / 2, c.y + (c.h - 32) / 2);
    }
}

bool quickClick(Rect r, int x, int y, void*) {
    for (int i = 0; i < pinnedCount() && i < QL; ++i)
        if (qlCell(r, i).contains(x, y)) { launch(pinnedAt(i)); return true; }
    return false;
}

// --- Папка -----------------------------------------------------------------
constexpr int FV_MAX = 12;

template <class F> void folderEach(F&& fn) {
    fs::Node* d = homeDir();
    if (!d) return;
    fs::list(d);
    int i = 0;
    for (fs::Node* c = d->firstChild; c && i < FV_MAX; c = c->nextSibling) {
        if ((c->flags & fs::NF_HIDDEN) || c->name[0] == '.') continue;
        fn(i++, c);
    }
}

Rect fvCell(Rect r, int i) {
    int cw = (r.w - 16) / 4, ch = (r.h - 44) / 3;
    return Rect(r.x + 8 + (i % 4) * cw, r.y + 38 + (i / 4) * ch, cw, ch);
}

void folderPaint(Painter& p, Rect r, void*) {
    const Theme& t = theme();
    headline(p, r, "Домашняя папка");
    folderEach([&](int i, fs::Node* c) {
        Rect cell = fvCell(r, i);
        p.icon(fileArt(c), 28, cell.x + (cell.w - 28) / 2, cell.y + 4);
        p.textIn(Rect(cell.x + 2, cell.y + 34, cell.w - 4, 18), c->name, fonts().caption, t.text, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
    });
}

bool folderClick(Rect r, int x, int y, void*) {
    fs::Node* hit = nullptr;
    folderEach([&](int i, fs::Node* c) { if (fvCell(r, i).contains(x, y)) hit = c; });
    if (hit) { openFile(hit); return true; }
    return false;
}

// --- Корзина ---------------------------------------------------------------
void trashPaint(Painter& p, Rect r, void*) {
    const Theme& t = theme();
    fs::Node* d = trashDir();
    int n = 0;
    if (d) { fs::list(d); for (fs::Node* c = d->firstChild; c; c = c->nextSibling) ++n; }
    p.iconCentered("trash-2", 64, Rect(r.x, r.y + 14, r.w, r.h - 50), n ? t.warning : t.textDim);
    char b[32]; numText(n, b); cat(b, " в корзине", 32);
    p.textIn(Rect(r.x, r.bottom() - 40, r.w, 26), n ? b : "Пусто", fonts().bold, t.text, AL_CENTER | AL_VCENTER);
}

bool trashClick(Rect, int, int, void*) {
    fs::Node* d = trashDir();
    if (!d) return false;
    char path[200];
    fs::pathOf(d, path, sizeof(path));
    launch("files", path);
    return true;
}

// --- Палитра ---------------------------------------------------------------
struct Pal { int last; };
constexpr int PAL_N = 12;
const u32 PAL[PAL_N] = { 0xE8513B, 0xF4BC3A, 0x3DBE7E, 0x35BFD2, 0x4F86F0, 0xA07CF0,
                         0xF57FB0, 0xFFE066, 0x7CF5C8, 0xFBF7EE, 0x8A94A6, 0x161B26 };

Rect palCell(Rect r, int i) {
    int s = (r.w - 24) / 4, h = (r.h - 76) / 3;
    return Rect(r.x + 12 + (i % 4) * s, r.y + 38 + (i / 4) * h, s - 6, h - 6);
}

void palHex(u32 c, char* o) {
    static const char H[] = "0123456789ABCDEF";
    o[0] = '#';
    for (int i = 0; i < 6; ++i) o[1 + i] = H[(c >> (20 - i * 4)) & 15];
    o[7] = 0;
}

void palPaint(Painter& p, Rect r, void* st) {
    const Theme& t = theme();
    Pal& s = *(Pal*)st;
    headline(p, r, "Палитра");
    for (int i = 0; i < PAL_N; ++i) {
        Rect c = palCell(r, i);
        p.fillRound(c, RADIUS_S, rgb(PAL[i]));
        p.strokeRound(c, RADIUS_S, 2, t.ink);
    }
    char b[64] = "Нажми, чтобы скопировать";
    if (s.last) { palHex(PAL[s.last - 1], b); cat(b, " скопирован", 64); }
    p.textIn(Rect(r.x + 12, r.bottom() - 34, r.w - 24, 22), b, fonts().caption, t.textDim, AL_CENTER | AL_VCENTER);
}

bool palClick(Rect r, int x, int y, void* st) {
    for (int i = 0; i < PAL_N; ++i)
        if (palCell(r, i).contains(x, y)) {
            char b[8]; palHex(PAL[i], b);
            clipboard::set(b, 7);
            ((Pal*)st)->last = i + 1;
            return true;
        }
    return false;
}

// --- Большой плеер ---------------------------------------------------------
Rect mediaBtn(Rect r, int i) { return Rect(r.x + r.w / 2 - 88 + i * 60, r.bottom() - 62, 56, 46); }

void mediaPaint(Painter& p, Rect r, void*) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    bool act = player::active();
    const NowPlaying& now = nowPlaying();
    Rect art(r.x + r.w / 2 - 56, r.y + 28, 112, 112);
    p.fillRound(art.offset(5, 5), RADIUS, t.hardShadow);
    if (now.art.px) p.blitScaledRound(now.art, art, RADIUS);
    else {
        p.fillRound(art, RADIUS, act ? t.accent : t.hover);
        p.iconCentered("disc-3", 64, art, act ? t.onAccent : t.textDim);
    }
    p.strokeRound(art, RADIUS, 2, t.ink);
    p.textIn(Rect(r.x + 16, r.y + 152, r.w - 32, 24), act && now.title[0] ? now.title : "Ничего не играет", F.bodySemi, t.text, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
    p.textIn(Rect(r.x + 16, r.y + 176, r.w - 32, 20), act ? now.artist[0] ? now.artist : player::format() : "Открой файл в Audias", F.caption, t.textDim, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
    u64 dur = player::durMs();
    Rect bar(r.x + 24, r.bottom() - 80, r.w - 48, 8);
    p.fillRound(bar, 4, t.hover);
    if (act && dur) p.fillRound(Rect(bar.x, bar.y, imax(8, (int)(bar.w * player::posMs() / dur)), 8), 4, t.accent);
    p.strokeRound(bar, 4, 1.5f, t.ink);
    static const char* const IC[3] = { "skip-back", "play", "skip-forward" };
    for (int i = 0; i < 3; ++i) {
        Rect b = mediaBtn(r, i);
        p.fillRound(b.offset(2, 2), RADIUS_S, t.hardShadow);
        p.fillRound(b, RADIUS_S, i == 1 ? t.accent : t.card);
        p.strokeRound(b, RADIUS_S, 2, t.ink);
        p.iconCentered(i == 1 && act && !player::paused() ? "pause" : IC[i], 20, b, i == 1 ? t.onAccent : t.text);
    }
}

bool mediaClick(Rect r, int x, int y, void*) {
    for (int i = 0; i < 3; ++i) {
        if (!mediaBtn(r, i).contains(x, y)) continue;
        if (i == 1 && player::active()) player::pause(!player::paused());
        else if (i == 1 || !player::step(i - 1)) launch("audias");
        return true;
    }
    return false;
}

// --- Свои виджеты ----------------------------------------------------------

// Отрывной календарь: как висел на кухне, с дырочками сверху.
void tearPaint(Painter& p, Rect r, void*) {
    const Theme& t = theme();
    rtc::DateTime d = rtc::local();
    Rect top(r.x, r.y, r.w, 44);
    p.fillRound4(top, (float)RADIUS_L, (float)RADIUS_L, 0, 0, t.accent);
    for (int i = 0; i < 2; ++i) p.fillCircle(r.x + r.w * (i + 1) / 3.0f, r.y + 14.0f, 5, t.hardShadow);
    char hd[12]; numText(d.year, hd);
    p.textIn(Rect(r.x, r.y + 18, r.w, 24), hd, fonts().bold, t.onAccent, AL_CENTER | AL_VCENTER);
    bool off = d.weekday == 0 || d.weekday == 6;
    char dn[8]; numText(d.day, dn);
    p.textIn(Rect(r.x, r.y + 48, r.w, r.h - 112), dn, font(96, 800), off ? t.danger : t.text, AL_CENTER | AL_VCENTER);
    p.textIn(Rect(r.x, r.bottom() - 62, r.w, 24), rtc::monthName(d.month), fonts().sub, t.text, AL_CENTER | AL_VCENTER);
    p.textIn(Rect(r.x, r.bottom() - 36, r.w, 22), rtc::weekdayName(d.weekday), fonts().body, t.textDim, AL_CENTER | AL_VCENTER);
}

// Помидор: 25 минут работаем, 5 отдыхаем, по кругу.
struct Pomo { int left; bool run, rest; u64 last; int done; };
constexpr int POMO_WORK = 25 * 60, POMO_REST = 5 * 60;
void pomoInit(void* st) { ((Pomo*)st)->left = POMO_WORK; }

void pomoTick(void* st) {
    Pomo& s = *(Pomo*)st;
    u64 n = nowSec();
    if (s.run && n != s.last) {
        s.left -= (int)(n - s.last);
        if (s.left <= 0) {
            if (!s.rest) ++s.done;
            s.rest = !s.rest;
            s.left = s.rest ? POMO_REST : POMO_WORK;
            notify("Помидор", s.rest ? "Отдых пять минут." : "За работу!", "clock", N_OK);
        }
    }
    s.last = n;
}

void pomoPaint(Painter& p, Rect r, void* st) {
    const Theme& t = theme();
    Pomo& s = *(Pomo*)st;
    float cx = r.x + r.w / 2.0f, cy = r.y + r.h / 2.0f - 6, R = imin(r.w, r.h) / 2.0f - 28;
    int all = s.rest ? POMO_REST : POMO_WORK;
    constexpr float TAU = 6.2831853f;
    float a0 = -TAU / 4;
    p.fillCircle(cx, cy, R, withAlpha(t.danger, 40));
    p.arc(cx, cy, R, 8, a0, a0 + TAU * (float)s.left / (float)all, s.rest ? t.success : t.danger);
    p.strokeCircle(cx, cy, R + 5, 2, t.ink);
    char b[8]; two(s.left / 60, b); b[2] = ':'; two(s.left % 60, b + 3);
    p.textIn(Rect(r.x, (int)cy - 26, r.w, 40), b, font(32, BOLD), t.text, AL_CENTER | AL_VCENTER);
    p.textIn(Rect(r.x, (int)cy + 12, r.w, 20), s.run ? (s.rest ? "отдых" : "работа") : "нажми", fonts().caption, t.textDim, AL_CENTER | AL_VCENTER);
    char c[24]; numText(s.done, c); cat(c, " готово", 24);
    p.textIn(Rect(r.x, r.bottom() - 28, r.w, 20), c, fonts().caption, t.textDim, AL_CENTER | AL_VCENTER);
}

bool pomoClick(Rect, int, int, void* st) { Pomo& s = *(Pomo*)st; s.run = !s.run; s.last = nowSec(); return true; }

// Фаза Луны. Синодический месяц от новолуния 6 января 2000, 18:14 UTC.
constexpr u64 NEW_MOON_EPOCH = 947182440;
constexpr u64 SYNODIC_SEC = 2551443;

// cos(2*pi*f), f в 0..1. Формула Бхаскары, точности на Луну хватает.
float cosTurn(float f) {
    float x = f < 0.5f ? f * 2 : (1.0f - f) * 2;    // 0..1 это 0..pi
    float q = x * (1 - x);
    float sinLike = 16 * q / (5 - 4 * q);           // sin(pi*x)
    float c2 = 1 - sinLike * sinLike;
    float root = c2 > 0 ? c2 : 0, g = 1;
    for (int i = 0; i < 6; ++i) g = (g + root / g) / 2;
    return x < 0.5f ? g : -g;
}

void moonPaint(Painter& p, Rect r, void*) {
    const Theme& t = theme();
    u64 age = (rtc::epoch() - NEW_MOON_EPOCH) % SYNODIC_SEC;
    int promille = (int)(age * 1000 / SYNODIC_SEC);
    float phase = promille / 1000.0f;
    float cx = r.x + r.w / 2.0f, cy = r.y + r.h / 2.0f - 12, R = imin(r.w, r.h) / 2.0f - 30;
    p.fillCircle(cx, cy, R, rgb(0x2A3040));
    // Освещённая часть построчно: терминатор - половина эллипса.
    float c = cosTurn(phase);
    for (int dy = -(int)R; dy <= (int)R; ++dy) {
        float h2 = R * R - (float)dy * dy;
        if (h2 <= 0) continue;
        float half = R;
        for (int i = 0; i < 6; ++i) half = (half + h2 / half) / 2;
        float a = phase < 0.5f ? cx + half * c : cx - half;
        float b = phase < 0.5f ? cx + half : cx - half * c;
        if (b > a) p.fill(Rect((int)a, (int)cy + dy, (int)(b - a) + 1, 1), rgb(0xF2E8C9));
    }
    p.strokeCircle(cx, cy, R, 2, t.ink);
    static const char* const N[8] = { "Новолуние", "Растущий серп", "Первая четверть", "Растущая Луна", "Полнолуние", "Убывающая Луна", "Последняя четверть", "Старая Луна" };
    p.textIn(Rect(r.x, r.bottom() - 40, r.w, 26), N[(promille + 62) / 125 % 8], fonts().bold, t.text, AL_CENTER | AL_VCENTER);
}

// Поговорка дня: меняется раз в сутки, клик даёт следующую.
const char* const SAYINGS[] = {
    "Семь раз отмерь, один раз отрежь.", "Тише едешь, дальше будешь.", "Без труда не вытащишь и рыбку из пруда.",
    "Работа не волк, в лес не убежит.", "Глаза боятся, а руки делают.", "Дело мастера боится.",
    "Век живи, век учись.", "Что написано пером, того не вырубишь топором.", "Лучше синица в руках, чем журавль в небе.",
    "Не откладывай на завтра то, что можно сделать сегодня.", "Терпение и труд всё перетрут.", "Повторение - мать учения.",
    "Не боги горшки обжигают.", "Утро вечера мудренее.", "Кончил дело, гуляй смело.",
};
constexpr int SAYINGS_N = sizeof(SAYINGS) / sizeof(SAYINGS[0]);

void sayPaint(Painter& p, Rect r, void* st) {
    const Theme& t = theme();
    u64 day = rtc::epoch() / 86400 + (u64)*(int*)st;
    headline(p, r, "Поговорка дня");
    p.textWrap(Rect(r.x + 18, r.y + 42, r.w - 36, r.h - 54), SAYINGS[day % SAYINGS_N], fonts().sub, t.text, 24);
}
bool sayClick(Rect, int, int, void* st) { ++*(int*)st; return true; }

// Жизнь Конвея на маленьком поле, замкнутом в тор. Вымерла - сеем заново.
constexpr int LIFE_W = 40, LIFE_H = 26;
struct Life { u8 c[LIFE_H][LIFE_W]; u32 seed; int gen; };

void lifeSeed(Life& l) {
    u32 s = l.seed * 2654435761u + (u32)wm::nowMs() + 1;
    for (int y = 0; y < LIFE_H; ++y)
        for (int x = 0; x < LIFE_W; ++x) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; l.c[y][x] = (s & 7) < 3; }
    l.seed = s; l.gen = 0;
}
void lifeInit(void* st) { lifeSeed(*(Life*)st); }

void lifeTick(void* st) {
    Life& l = *(Life*)st;
    u8 next[LIFE_H][LIFE_W];
    int alive = 0;
    for (int y = 0; y < LIFE_H; ++y)
        for (int x = 0; x < LIFE_W; ++x) {
            int n = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    if ((dx || dy) && l.c[(y + dy + LIFE_H) % LIFE_H][(x + dx + LIFE_W) % LIFE_W]) ++n;
            next[y][x] = n == 3 || (n == 2 && l.c[y][x]);
            alive += next[y][x];
        }
    for (int y = 0; y < LIFE_H; ++y) for (int x = 0; x < LIFE_W; ++x) l.c[y][x] = next[y][x];
    if (alive < 6 || ++l.gen > 400) lifeSeed(l);
}

void lifePaint(Painter& p, Rect r, void* st) {
    const Theme& t = theme();
    Life& l = *(Life*)st;
    headline(p, r, "Жизнь");
    int s = imax(2, imin((r.w - 24) / LIFE_W, (r.h - 50) / LIFE_H));
    int x0 = r.x + (r.w - s * LIFE_W) / 2, y0 = r.y + 38;
    for (int y = 0; y < LIFE_H; ++y)
        for (int x = 0; x < LIFE_W; ++x)
            if (l.c[y][x]) p.fill(Rect(x0 + x * s, y0 + y * s, s - 1, s - 1), t.accent);
}
bool lifeClick(Rect, int, int, void* st) { lifeSeed(*(Life*)st); return true; }

// Сколько дней до Нового года.
void countPaint(Painter& p, Rect r, void*) {
    const Theme& t = theme();
    rtc::DateTime d = rtc::local();
    int left = rtc::daysInMonth(d.year, d.month) - d.day + 1;
    for (int m = d.month + 1; m <= 12; ++m) left += rtc::daysInMonth(d.year, m);
    headline(p, r, "До Нового года");
    char b[12]; numText(left, b);
    p.textIn(Rect(r.x, r.y + 36, r.w, r.h - 76), b, font(64, 800), t.accent, AL_CENTER | AL_VCENTER);
    p.textIn(Rect(r.x, r.bottom() - 40, r.w, 24), "дней", fonts().bold, t.textDim, AL_CENTER | AL_VCENTER);
}

const ExtWidget TABLE[] = {
    { { 130, "День рождения", "sparkles", 280, 170 }, "Сколько дней осталось", 60000, false, 0, nullptr, nullptr, birthdayPaint, birthdayClick },
    { { 100, "Бинарные часы", "binary", 240, 200 }, "Время в двоичном виде", 1000, false, 0, nullptr, nullptr, binaryPaint, nullptr },
    { { 101, "Калькулятор", "calculator", 240, 300 }, "Посчитать простое", 0, false, sizeof(Calc), nullptr, nullptr, calcPaint, calcClick },
    { { 102, "Пятнашки", "layout-grid", 260, 300 }, "Расставь костяшки по порядку", 0, false, sizeof(Puzzle), puzzleInit, nullptr, puzzlePaint, puzzleClick },
    { { 103, "Нечёткие часы", "clock", 280, 130 }, "Время словами", 30000, false, 0, nullptr, nullptr, fuzzyPaint, nullptr },
    { { 104, "Таймер", "timer", 260, 190 }, "Обратный отсчёт", 500, false, sizeof(Timer), timerInit, timerTick, timerPaint, timerClick },
    { { 105, "Процессор", "cpu", 300, 170 }, "График загрузки", 1000, false, sizeof(Graph), nullptr, cpuTick, cpuPaint, nullptr },
    { { 106, "Память", "memory-stick", 300, 170 }, "Сколько занято", 1000, false, sizeof(Graph), nullptr, memTick, memPaint, nullptr },
    { { 107, "Сеть", "activity", 300, 170 }, "Скорость приёма и отдачи", 1000, false, sizeof(Graph), nullptr, netTick, netPaint, nullptr },
    { { 108, "Диск", "hard-drive", 280, 130 }, "Сколько места занято", 5000, false, 0, nullptr, nullptr, diskPaint, nullptr },
    { { 109, "Быстрый запуск", "layout-grid", 260, 150 }, "Любимые приложения", 0, false, 0, nullptr, nullptr, quickPaint, quickClick },
    { { 110, "Папка", "folder", 340, 240 }, "Содержимое домашней папки", 5000, false, 0, nullptr, nullptr, folderPaint, folderClick },
    { { 111, "Корзина", "trash-2", 140, 150 }, "Что удалено", 5000, false, 0, nullptr, nullptr, trashPaint, trashClick },
    { { 112, "Палитра", "palette", 260, 230 }, "Скопировать цвет", 0, false, sizeof(Pal), nullptr, nullptr, palPaint, palClick },
    { { 113, "Плеер", "music", 320, 320 }, "Большой плеер с обложкой", 1000, false, 0, nullptr, nullptr, mediaPaint, mediaClick },
    { { 114, "Отрывной календарь", "calendar-days", 220, 260 }, "Как на кухне у бабушки", 60000, false, 0, nullptr, nullptr, tearPaint, nullptr },
    { { 115, "Помидор", "clock", 230, 240 }, "25 минут работы, 5 отдыха", 1000, false, sizeof(Pomo), pomoInit, pomoTick, pomoPaint, pomoClick },
    { { 116, "Луна", "moon", 210, 240 }, "Фаза Луны сегодня", 600000, false, 0, nullptr, nullptr, moonPaint, nullptr },
    { { 117, "Поговорка", "sticky-note", 300, 140 }, "Каждый день новая", 3600000, false, sizeof(int), nullptr, nullptr, sayPaint, sayClick },
    { { 118, "Жизнь", "hash", 300, 240 }, "Клеточный автомат на столе", 300, false, sizeof(Life), lifeInit, lifeTick, lifePaint, lifeClick },
    { { 131, "Погода", "cloud-sun", 300, 190 }, "Сейчас и на четыре дня", 30000, false, 0, nullptr, weatherWidgetTick, weatherPaint, weatherClick },
    { { 119, "До Нового года", "star", 220, 170 }, "Сколько дней осталось", 3600000, false, 0, nullptr, nullptr, countPaint, nullptr },
};
constexpr int COUNT = sizeof(TABLE) / sizeof(TABLE[0]);
}

int extWidgetCount() { return COUNT + gadgetCount(); }
const ExtWidget* extWidgetAt(int i) { return i >= 0 && i < COUNT ? &TABLE[i] : gadgetAt(i - COUNT); }
const ExtWidget* extWidgetByKind(int kind) {
    if (kind >= WK_CUSTOM_FIRST) return customWidgetByKind(kind);
    for (int i = 0; i < extWidgetCount(); ++i) if (extWidgetAt(i)->info.kind == kind) return extWidgetAt(i);
    return nullptr;
}

void numToText(int value, char* out) {
    char digits[12];
    int n = 0, k = 0;
    do { digits[n++] = (char)('0' + value % 10); value /= 10; } while (value);
    while (n) out[k++] = digits[--n];
    out[k] = 0;
}

void* extWidgetState(const ExtWidget* w) {
    if (!w->stateSize) return nullptr;
    u8* s = (u8*)allocBytes((u64)w->stateSize);
    if (!s) return nullptr;
    for (int i = 0; i < w->stateSize; ++i) s[i] = 0;
    if (w->info.kind >= WK_CUSTOM_FIRST) customStateInit(s, w->info.kind);
    if (w->init) w->init(s);
    return s;
}
}
