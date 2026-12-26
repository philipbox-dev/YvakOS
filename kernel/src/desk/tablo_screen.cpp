// ЫвакОС - Табло: перекидное табло, как на вокзале, вместо рабочего стола.
//
// Расписание лежит в ~/Табло.txt (разбор в tablo_board.hpp), файл перечитывается сам.
// Каждая буква - пластинка из двух половинок на оси. Чтобы сменить букву, пластинка
// несколько раз перекидывается через другие. Рисунок каждой буквы готовится один раз,
// в кадре половинки только сжимаются по высоте, поэтому 400 ячеек стоят недорого.
#include "applist.hpp"
#include "fileutil.hpp"
#include "tablo_board.hpp"
#include "../apps/shell.hpp"
#include "../audio/mixer.hpp"
#include "../drivers/rtc.hpp"
#include "../ui/glow.hpp"
#include "../ui/locale.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
using namespace tablo;

constexpr int ROWS = 8;
// Колонки в ячейках: время, что, где, статус.
constexpr int COLS[] = { 5, 21, 9, 12 };
constexpr const char* HEADS[] = { "ВРЕМЯ", "ЧТО БУДЕТ", "ГДЕ", "СТАТУС" };
constexpr int NCOL = 4, CELLS = 5 + 21 + 9 + 12;
constexpr int CLOCK = 5;
constexpr int FLIP_MS = 62, FRAME_MS = 30, IDLE_MS = 200, NEWS_STEP_MS = 32;
constexpr int DOT_ROWS = 20;
constexpr Color BACK_TOP = rgb(0x1D2024), BACK_LOW = rgb(0x101214), PLATE = rgb(0x24282D), PLATE_LOW = rgb(0x1E2226);
constexpr Color WHITE = rgb(0xF4F1E6), YELLOW = rgb(0xFFC81E), GREEN = rgb(0x7FE08D), DIM = rgb(0x8B929B);

const char SAMPLE[] =
    "# Сегодня\n"
    "\n"
    "08:00 | Подъём | Дом\n"
    "09:00 | Чай с баранками | Кухня\n"
    "10:00 | Большие дела | Каб. 1\n"
    "12:30 | Обед | Столовая\n"
    "14:00 | Дела поменьше | Каб. 1\n"
    "16:00 | Полдник | Кухня\n"
    "пн-пт 18:00 | Домой | Проходная\n"
    "сб,вс 18:00 | Прогулка | Парк\n"
    "20:00 | Кино | Диван\n"
    "23:00 | Отбой | Кровать | Не шуметь\n"
    "\n"
    "Это перекидное табло. Щёлкните по нему дважды, чтобы вписать своё расписание\n"
    "Строка без времени бежит здесь, внизу. Сохранили файл, и табло перещёлкнулось само\n";

struct Cell { u32 now = ' ', via = ' ', want = ' '; int flips = 0; u64 t0 = 0; u8 tint = 0, wantTint = 0; };

struct Tiles {
    static constexpr int MAX = 360;   // буквы четырёх цветов
    struct T { u32 key; Surface s; };
    T t[MAX];
    int n = 0, w = 0, h = 0, k = 1, size = 0;

    void setup(int w_, int h_, int k_) {
        if (w == w_ && h == h_ && k == k_) return;
        clear();
        w = w_; h = h_; k = k_;
    }
    void clear() { for (int i = 0; i < n; ++i) t[i].s.release(); n = 0; }

    static Color tintOf(int tint) { return tint == 1 ? YELLOW : tint == 2 ? GREEN : tint == 3 ? DIM : WHITE; }

    const Surface* get(u32 cp, int tint) {
        u32 key = cp | (u32)tint << 24;
        for (int i = 0; i < n; ++i) if (t[i].key == key) return &t[i].s;
        if (n == MAX) clear();
        Surface& s = t[n].s;
        if (!s.alloc(w * k, h * k)) return nullptr;
        s.scale = k;
        t[n++].key = key;
        Painter p(s);
        float r = (float)h / 11;
        p.fillRound(Rect(0, 0, w, h), r, rgb(0x0A0B0D));
        p.fillRound4(Rect(1, 1, w - 2, h / 2 - 1), r - 1, r - 1, 0, 0, PLATE);
        p.fillRound4(Rect(1, h / 2, w - 2, h - h / 2 - 1), 0, 0, r - 1, r - 1, PLATE_LOW);
        p.hline(3, 1, w - 6, rgba(0xFFFFFF, 26));
        if (cp != ' ') paintGlyph(p, cp, tintOf(tint));
        // Ось: тёмная щель и две защёлки по краям.
        p.fill(Rect(0, h / 2 - 1, w, 2), rgb(0x08090A));
        int pin = imax(2, h / 16);
        p.fill(Rect(0, h / 2 - pin, imax(1, w / 16), pin * 2), rgb(0x4A5058));
        p.fill(Rect(w - imax(1, w / 16), h / 2 - pin, imax(1, w / 16), pin * 2), rgb(0x4A5058));
        return &s;
    }

    void paintGlyph(Painter& p, u32 cp, Color c) {
        char u[5]; int m = 0;
        if (cp < 0x80) u[m++] = (char)cp;
        else if (cp < 0x800) { u[m++] = (char)(0xC0 | cp >> 6); u[m++] = (char)(0x80 | (cp & 63)); }
        else { u[m++] = (char)(0xE0 | cp >> 12); u[m++] = (char)(0x80 | (cp >> 6 & 63)); u[m++] = (char)(0x80 | (cp & 63)); }
        u[m] = 0;
        // Крупнее 96 шрифта нет: большие цифры часов рисую в малом размере и растягиваю.
        const Face* f = h > 90 ? font(96, 800) : font(h * 3 / 4, BOLD, MONO);
        if (h <= 90) { p.textIn(Rect(0, 0, w, h), u, f, c, AL_CENTER | AL_VCENTER); return; }
        Surface g;
        int gw = 96, gh = 124;
        if (!g.alloc(gw * k, gh * k)) return;
        g.scale = k;
        Painter gp(g);
        gp.textIn(Rect(0, 0, gw, gh), u, f, c, AL_CENTER | AL_VCENTER);
        int dh = h * 11 / 10, dw = dh * gw / gh;
        p.blitScaled(g, Rect((w - dw) / 2, (h - dh) / 2, dw, dh), true);
        g.release();
    }
};

// Полоса исходной картинки, сжатая по высоте в dst.
void half(Painter& p, const Surface& s, bool top, Rect dst) {
    if (dst.h <= 0) return;
    int mid = s.h / 2;
    Surface part;
    part.px = s.row(top ? 0 : mid);
    part.w = s.w; part.h = top ? mid : s.h - mid;
    part.stride = s.stride;
    part.scale = s.scale;
    p.blitScaled(part, dst, true);
}

u32 randomCp(u32& seed) {
    seed = seed * 1664525u + 1013904223u;
    u32 v = (seed >> 16) % 42;
    return v < 32 ? 0x410 + v : '0' + (v - 32);
}

class TabloScreen : public Window {
public:
    TabloScreen()
        : Window("Табло", wm::screenW(), wm::screenH(), WF_POPUP | WF_DESKTOP | WF_NOTASKBAR | WF_NOSHADOW | WF_NOMIN) {
        radius = 0;
        solidBg = true;
        setFrame(Rect(0, 0, wm::screenW(), wm::screenH()));
        seed_ = (u32)rtc::epoch() | 1;
        loadFile();
        refresh(true);
        setTimer(FRAME_MS);
    }
    ~TabloScreen() override { small_.clear(); big_.clear(); news_.release(); if (text_) freeBytes(text_); }

    Color background() const override { return BACK_LOW; }
    void onResize() override { dirtyAll = true; invalidate(); }

    void paint(Painter& p) override {
        measure();
        k_ = p.pixelScale();
        small_.setup(cw_, ch_, k_);
        big_.setup(clockW_, clockH_, k_);
        int W = clientW(), H = clientH();
        Rect clip = p.clipLocal();
        p.gradientV(Rect(0, 0, W, H), BACK_TOP, BACK_LOW);
        if (clip.y < top_) paintHead(p);
        for (int c = 0; c < NCOL; ++c)
            p.textIn(Rect(colX(c), top_ - headH(), colW(c), headH()), HEADS[c], font(imax(14, ch_ * 2 / 5), SEMIBOLD), YELLOW, AL_LEFT | AL_VCENTER);
        for (int r = 0; r < ROWS; ++r) {
            int i = 0;
            for (int c = 0; c < NCOL; ++c)
                for (int j = 0; j < COLS[c]; ++j, ++i) {
                    Rect b(colX(c) + j * pitch_, rowY(r), cw_, ch_);
                    if (p.visible(b)) paintCell(p, small_, rows_[r][i], b);
                }
        }
        Rect nb = newsRect();
        if (p.visible(nb)) paintNews(p, nb);
    }

    void onTimer() override {
        u64 now = wm::nowMs();
        if (now >= nextCheck_) {
            nextCheck_ = now + 1000;
            bool fresh = loadFile();
            refresh(fresh);
        }
        bool moving = false;
        for (int r = 0; r < ROWS; ++r) {
            int from = CELLS, to = -1;
            for (int i = 0; i < CELLS; ++i) if (step(rows_[r][i], now)) { from = imin(from, i); to = i; }
            if (to < 0) continue;
            moving = true;
            invalidate(Rect(cellX(from), rowY(r), cellX(to) - cellX(from) + cw_, ch_));
        }
        for (int i = 0; i < CLOCK; ++i) if (step(clock_[i], now)) { moving = true; invalidate(clockRect(i)); }
        if (news_.px && now >= newsAt_) {
            newsAt_ = now + NEWS_STEP_MS;
            newsPos_ = (newsPos_ + 1) % (news_.w + dotsWide());
            invalidate(newsRect());
        }
        setTimer(moving || news_.px ? FRAME_MS : IDLE_MS);
    }

    void onMouse(const MouseEvent& e) override {
        if (e.type != MOUSE_DOWN || e.button != BTN_LEFT || e.clicks < 2) return;
        char path[200];
        filePath(path);
        if (!fs::resolve(path, nullptr)) fs::writePath(path, SAMPLE, sizeof(SAMPLE) - 1);
        launch("notepad", path);
    }

private:
    Cell rows_[ROWS][CELLS], clock_[CLOCK];
    Tiles small_, big_;
    Board board_;
    char* text_ = nullptr;
    u64 size_ = ~0ull;
    u32 mtime_ = 0;
    Surface news_;                 // текст бегущей строки, точка картинки - одна лампочка
    int newsPos_ = 0;
    u64 newsAt_ = 0, nextCheck_ = 0;
    int minute_ = -1;
    u32 seed_ = 1;
    int k_ = 1;
    int cw_ = 30, ch_ = 48, pitch_ = 32, gap_ = 20, left_ = 0, top_ = 0, rowPitch_ = 0, clockW_ = 60, clockH_ = 90, dot_ = 6;

    void measure() {
        int W = clientW(), H = clientH();
        gap_ = imax(8, W / 70);
        pitch_ = (W * 93 / 100 - (NCOL - 1) * gap_) / CELLS;
        cw_ = pitch_ - imax(1, pitch_ / 16);
        rowPitch_ = imin(H * 56 / 100 / ROWS, pitch_ * 9 / 5);
        ch_ = (rowPitch_ - imax(3, rowPitch_ / 9)) & ~1;
        left_ = (W - (CELLS * pitch_ + (NCOL - 1) * gap_)) / 2;
        clockH_ = (H * 15 / 100) & ~1;
        clockW_ = clockH_ * 7 / 10;
        dot_ = imax(3, imin(H * 12 / 100 / DOT_ROWS, W / 200));
        // Всё вместе по середине экрана: шапка, строки, лампочки.
        int body = clockH_ + headH() * 2 + ROWS * rowPitch_ + newsH();
        int air = imax(0, H - body) / 4;
        headY_ = air;
        top_ = air + clockH_ + air / 2 + headH() + headH() / 2;
    }
    int headY_ = 0;
    int headH() const { return imax(22, ch_ * 3 / 4); }
    int newsH() const { return DOT_ROWS * dot_ + dot_ * 4; }
    int dotsWide() const { return (clientW() - 2 * left_ - 4 * dot_) / dot_; }
    int colX(int c) const { int x = left_; for (int i = 0; i < c; ++i) x += COLS[i] * pitch_ + gap_; return x; }
    int colW(int c) const { return COLS[c] * pitch_; }
    int cellX(int i) const { int c = 0; while (c < NCOL - 1 && i >= COLS[c]) i -= COLS[c++]; return colX(c) + i * pitch_; }
    int rowY(int r) const { return top_ + r * rowPitch_; }
    Rect newsRect() const {
        int y = rowY(ROWS), h = newsH();
        return Rect(left_, y + imax(0, (clientH() - y - h) / 2), clientW() - 2 * left_, h);
    }
    Rect clockRect(int i) const {
        int gap = imax(3, clockW_ / 14), colon = clockW_ * 2 / 5;
        int w = 4 * clockW_ + colon + 4 * gap, x = clientW() - left_ - w;
        for (int j = 0; j < i; ++j) x += (j == 2 ? colon : clockW_) + gap;
        return Rect(x, headY_, i == 2 ? colon : clockW_, clockH_);
    }

    static void filePath(char* out) {
        int k = 0;
        for (const char* s = shell::userHome(); *s && k < 170; ++s) out[k++] = *s;
        for (const char* s = "/Табло.txt"; *s; ++s) out[k++] = *s;
        out[k] = 0;
    }

    // true - расписание поменялось.
    bool loadFile() {
        char path[200];
        filePath(path);
        fs::Node* f = fs::resolve(path, nullptr);
        if (!f) {
            // Пример кладу один раз в каждый дом: удалили файл нарочно, значит, пусть будет пусто.
            // Отметка хранит сам дом: до входа он другой, и пример остался бы там.
            if (strcmp(cfg("tablo.sample", ""), shell::userHome()) != 0 && fs::writePath(path, SAMPLE, sizeof(SAMPLE) - 1)) {
                setCfg("tablo.sample", shell::userHome());
                f = fs::resolve(path, nullptr);
            }
        }
        u64 size = f && !f->isDir ? fs::sizeOf(f) : 0;
        u32 mt = f ? f->mtime : 0;
        if (size == size_ && mt == mtime_) return false;
        size_ = size; mtime_ = mt;
        if (text_) freeBytes(text_);
        text_ = nullptr;
        board_ = Board();
        if (size && size < (1u << 20) && (text_ = (char*)allocBytes(size))) {
            i64 got = fs::readAt(f, 0, text_, size);
            if (got > 0) parse(text_, (int)got, board_);
        }
        buildNews();
        return true;
    }

    void buildNews() {
        news_.release();
        newsPos_ = 0;
        static char line[2048];
        int k = 0;
        for (int i = 0; i < board_.nnews; ++i) {
            for (int j = 0; j < board_.news[i].n && k < 2000; ++j) line[k++] = board_.news[i].s[j];
            for (const char* s = "    \xE2\x80\xA2    "; *s && k < 2040; ++s) line[k++] = *s;
        }
        // Обрезка посреди буквы нарисовала бы мусор.
        while (k && ((u8)line[k - 1] & 0xC0) == 0x80 && k >= 2000) --k;
        line[k] = 0;
        if (!k) return;
        const Face* f = font(16, BOLD, MONO);
        if (!news_.alloc(imin(textWidth(f, line) + 2, 16000), DOT_ROWS)) return;
        Painter p(news_);
        p.textIn(Rect(0, 0, news_.w, DOT_ROWS), line, f, rgb(0xFFFFFF), AL_LEFT | AL_VCENTER);
    }

    static void putText(u32* out, int cells, const char* s) {
        s = ui::locale::part(s);
        toCells({ s, (int)strlen(s) }, out, cells);
    }

    void refresh(bool force) {
        rtc::DateTime d = rtc::local();
        int now = d.hour * 60 + d.minute;
        if (now == minute_ && !force) return;
        minute_ = now;
        u32 hm[CLOCK] = { u32('0' + d.hour / 10), u32('0' + d.hour % 10), ':', u32('0' + d.minute / 10), u32('0' + d.minute % 10) };
        for (int i = 0; i < CLOCK; ++i) aim(clock_[i], hm[i], 0, 1, i);
        Shown s[ROWS];
        int n = tablo::visible(board_, (d.weekday + 6) % 7, now, s, ROWS);
        int turning = 0;
        for (int r = 0; r < ROWS; ++r) {
            u32 want[CELLS];
            for (u32& c : want) c = ' ';
            int tint = 0, statusTint = 0;
            if (r < n) fillRow(want, s[r], tint, statusTint);
            for (int i = 0; i < CELLS; ++i) {
                bool status = i >= CELLS - COLS[NCOL - 1];
                turning += aim(rows_[r][i], want[i], status ? statusTint : i < COLS[0] && !tint ? 1 : tint, 3, i / 2 + r * 3);
            }
        }
        if (turning > 12) clatter(turning);
        invalidate(Rect(0, 0, clientW(), top_));
        setTimer(FRAME_MS);
    }

    void fillRow(u32* want, const Shown& s, int& tint, int& statusTint) {
        const Row& r = *s.row;
        want[0] = '0' + r.minute / 600; want[1] = '0' + r.minute / 60 % 10; want[2] = ':';
        want[3] = '0' + r.minute % 60 / 10; want[4] = '0' + r.minute % 10;
        toCells(r.what, want + COLS[0], COLS[1]);
        toCells(r.where, want + COLS[0] + COLS[1], COLS[2]);
        u32* st = want + COLS[0] + COLS[1] + COLS[2];
        statusTint = s.phase == PH_NOW ? 2 : s.phase == PH_SOON ? 1 : 0;
        if (s.phase == PH_TOMORROW) tint = statusTint = 3;
        if (r.status.n) { toCells(r.status, st, COLS[3]); return; }
        if (s.phase == PH_NOW) putText(st, COLS[3], "ИДЁТ");
        else if (s.phase == PH_TOMORROW) putText(st, COLS[3], "ЗАВТРА");
        else if (s.phase == PH_SOON) {
            char b[24]; int k = 0;
            for (const char* q = ui::locale::part("ЧЕРЕЗ "); *q && k < 16; ++q) b[k++] = *q;
            if (s.left >= 10) b[k++] = (char)('0' + s.left / 10);
            b[k++] = (char)('0' + s.left % 10);
            b[k] = 0;
            for (const char* q = ui::locale::part(" МИН"); *q && k < 23; ++q) b[k++] = *q;
            toCells({ b, k }, st, COLS[3]);
        }
    }

    // Задать ячейке букву. Далёкие ячейки стартуют чуть позже, и смена идёт волной.
    int aim(Cell& c, u32 cp, int tint, int extra, int delay) {
        if (c.want == cp && c.wantTint == tint) return 0;
        c.want = cp; c.wantTint = (u8)tint;
        seed_ = seed_ * 1664525u + 1013904223u;
        c.flips = extra <= 1 ? 1 : 2 + (int)((seed_ >> 20) % (u32)(extra * 2));
        c.via = c.flips == 1 ? cp : randomCp(seed_);
        c.t0 = wm::nowMs() + (u64)delay * 14;
        return 1;
    }

    bool step(Cell& c, u64 now) {
        if (!c.flips) return false;
        if (now < c.t0) return false;
        while (c.flips && now - c.t0 >= FLIP_MS) {
            c.now = c.via;
            c.tint = c.wantTint;
            c.t0 += FLIP_MS;
            if (--c.flips) c.via = c.flips == 1 ? c.want : randomCp(seed_);
        }
        return true;
    }

    void paintCell(Painter& p, Tiles& t, const Cell& c, Rect b) {
        u64 now = wm::nowMs();
        const Surface* a = t.get(c.now, c.tint);
        if (!a) return;
        if (!c.flips || now <= c.t0) { p.blit(*a, b.x, b.y); return; }
        // get мог сбросить полный набор, поэтому старую пластинку беру ещё раз после новой.
        const Surface* n = t.get(c.via, c.wantTint);
        a = t.get(c.now, c.tint);
        if (!n || !a) return;
        int mid = b.h / 2, f = (int)imin((int)(now - c.t0), FLIP_MS) * 256 / FLIP_MS;
        half(p, *n, true, Rect(b.x, b.y, b.w, mid));
        half(p, *a, false, Rect(b.x, b.y + mid, b.w, b.h - mid));
        if (f < 128) {
            int h = mid * (128 - f) / 128;
            Rect r(b.x, b.y + mid - h, b.w, h);
            half(p, *a, true, r);
            p.fill(r, rgba(0x000000, (u32)f));
        } else {
            int h = (b.h - mid) * (f - 128) / 128;
            Rect r(b.x, b.y + mid, b.w, h);
            half(p, *n, false, r);
            p.fill(r, rgba(0x000000, (u32)(256 - f) / 2));
        }
    }

    void paintHead(Painter& p) {
        rtc::DateTime d = rtc::local();
        char title[96], date[96];
        int k = 0;
        if (board_.title.n) for (; k < board_.title.n && k < 95; ++k) title[k] = board_.title.s[k];
        title[k] = 0;
        int w = clockRect(0).x - left_ - 24;
        p.textIn(Rect(left_, headY_, w, clockH_ * 3 / 5), k ? title : "Табло", font(clockH_ / 2, 800), WHITE, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        k = 0;
        auto put = [&](const char* s) { for (s = ui::locale::part(s); *s && k < 95; ++s) date[k++] = *s; };
        put(rtc::weekdayName(d.weekday)); put(", ");
        if (d.day >= 10) date[k++] = (char)('0' + d.day / 10);
        date[k++] = (char)('0' + d.day % 10);
        put(" "); put(rtc::monthName(d.month));
        date[k] = 0;
        p.textIn(Rect(left_, headY_ + clockH_ * 3 / 5, w, clockH_ * 2 / 5), date, font(imax(18, clockH_ / 5), MEDIUM), DIM, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        for (int i = 0; i < CLOCK; ++i) {
            Rect r = clockRect(i);
            if (i != 2) { if (p.visible(r)) paintCell(p, big_, clock_[i], r); continue; }
            float cr = (float)clockH_ / 20;
            p.fillCircle((float)r.x + (float)r.w / 2, (float)r.y + (float)r.h * 0.34f, cr, YELLOW);
            p.fillCircle((float)r.x + (float)r.w / 2, (float)r.y + (float)r.h * 0.66f, cr, YELLOW);
        }
    }

    // Лампочки: восемь яркостей заранее, дальше только копирование.
    void paintNews(Painter& p, Rect r) {
        p.fillRound(r, 8, rgb(0x0A0906));
        p.strokeRound(r, 8, 2, rgb(0x33363B));
        constexpr int LEVELS = 8;
        Surface dots[LEVELS];
        for (int i = 0; i < LEVELS; ++i) {
            if (!dots[i].alloc(dot_ * k_, dot_ * k_)) return;
            dots[i].scale = k_;
            Painter d(dots[i]);
            float c = (float)dot_ / 2;
            d.fillCircle(c, c, c * 0.82f, mix(rgb(0x241A08), rgb(0xFFAE1A), (u32)(i * 255 / (LEVELS - 1))));
        }
        int wide = dotsWide(), x0 = r.x + (r.w - wide * dot_) / 2, y0 = r.y + dot_ * 2;
        Rect clip = p.clipLocal();
        int from = iclamp((clip.x - x0) / dot_, 0, wide), to = iclamp((clip.right() - x0) / dot_ + 1, 0, wide);
        for (int y = 0; y < DOT_ROWS; ++y)
            for (int x = from; x < to; ++x) {
                int sx = x + newsPos_ - wide;
                int a = news_.px && sx >= 0 && sx < news_.w ? (int)(news_.row(y)[sx] >> 24) : 0;
                p.blit(dots[a * (LEVELS - 1) / 255], x0 + x * dot_, y0 + y * dot_);
            }
        for (Surface& s : dots) s.release();
    }

    // Стук пластинок: короткие щелчки, сначала густо, потом реже. Один звук на всю смену.
    void clatter(int cells) {
        if (!cfgInt("tablo.sound", 1)) return;
        constexpr u32 RATE = 24000, LEN = RATE * 9 / 10;
        static i16* pcm = nullptr;
        static int playing = -1;
        if (playing >= 0 && audio::mixer::alive(playing)) return;
        if (!pcm && !(pcm = (i16*)allocBytes(LEN * 2))) return;
        static i32 acc[LEN];
        memset(acc, 0, sizeof(acc));
        int clicks = imin(120, 20 + cells / 3);
        for (int i = 0; i < clicks; ++i) {
            u32 a = randomU(), at = (a % 1000) * (randomU() % 1000) / 1000 * (LEN - 400) / 1000;
            i32 amp = 500 + (i32)(randomU() % 1300);
            for (u32 j = 0; j < 300; ++j) {
                i32 noise = (i32)(randomU() & 0xFFFF) - 32768;
                i32 env = (i32)((300 - j) * (300 - j) / 300);
                acc[at + j] += noise * amp / 32768 * env / 300;
            }
        }
        i32 low = 0;
        for (u32 i = 0; i < LEN; ++i) {
            low += (acc[i] - low) / 3;             // пластмасса глуше чистого шума
            pcm[i] = (i16)iclamp(low, -20000, 20000);
        }
        playing = audio::mixer::openSample("Табло", pcm, LEN, RATE, 1, audio::mixer::CAT_SYSTEM);
    }
    u32 randomU() { seed_ = seed_ * 1664525u + 1013904223u; return seed_ >> 8; }
};

Window* g_tablo = nullptr;
}

void tabloScreenCreate() {
    if (g_tablo) return;
    g_tablo = new TabloScreen();
    wm::add(g_tablo, false);
}
}
