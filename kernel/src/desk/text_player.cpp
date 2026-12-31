// ЫвакОС - плеер текстового режима, см. text_player.hpp.
#include "text_player.hpp"
#include "desk.hpp"
#include "fileutil.hpp"
#include "music_cache.hpp"
#include "player.hpp"
#include "../cpu/pit.hpp"
#include "../drivers/keyboard.hpp"
#include "../fs/mount.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"
#include "../media/media.hpp"
#include "../sched/sched.hpp"

namespace yvak::desk::tgrid {
namespace {
constexpr int MAX_SONGS = 3000, MAX_DEPTH = 8, STACK = 512;
constexpr u32 FULL_BLOCK = 0x2588, LOWER_HALF = 0x2584, UPPER_HALF = 0x2580;
constexpr u32 SHADES[] = { ' ', 0x2591, 0x2592, 0x2593, 0x2588 };

constexpr int PATH = 256;
// Файл хранится путём: пока он в списке, его могут удалить.
struct Song { char path[PATH]; char title[96]; char artist[64]; u32 ms; };

// Список пополняет и очищает поток поиска, читает экран.
Song* g_songs = nullptr;
volatile int g_count = 0;
volatile bool g_searching = false, g_quiet = false, g_forget = false;    // g_forget - вышли из системы, список чужой
bool g_thread = false;
u32 g_mounts = 0;                              // какие диски уже просмотрены

void copy(char* d, const char* s, int cap) {
    int i = 0;
    for (; s && s[i] && i < cap - 1; ++i) d[i] = s[i];
    while (i > 0 && s[i] && (static_cast<u8>(s[i]) & 0xC0) == 0x80) --i;     // букву пополам не резать
    d[i] = 0;
}

u32 mountsNow() {
    u32 h = 2166136261u;
    for (int i = 0; i < mount::count(); ++i) { const mount::Mounted* m = mount::at(i); h = (h ^ static_cast<u32>(m && m->used ? reinterpret_cast<u64>(m->root) : 0)) * 16777619u; }
    return h;
}

int indexOf(const char* path) { for (int i = 0; i < g_count; ++i) if (!strcmp(g_songs[i].path, path)) return i; return -1; }

void addSong(fs::Node* f) {
    char path[PATH];
    fs::pathOf(f, path, PATH);
    if (g_count >= MAX_SONGS || indexOf(path) >= 0) return;
    Song& s = g_songs[g_count];
    s = Song{};
    copy(s.path, path, PATH);
    static musiccache::Entry e;                // только поток поиска
    if (musiccache::read(f, e)) { copy(s.title, e.title, sizeof(s.title)); copy(s.artist, e.artist, sizeof(s.artist)); s.ms = e.ms; }
    if (!s.title[0]) copy(s.title, f->name, sizeof(s.title));
    __atomic_store_n(&g_count, g_count + 1, __ATOMIC_RELEASE);
}

void walk(fs::Node* root) {
    struct Todo { fs::Node* dir; int depth; };
    static Todo todo[STACK];
    static fs::Node* files[1024];
    int n = 0;
    todo[n++] = { root, 0 };
    while (n && g_count < MAX_SONGS && !g_forget) {
        const Todo t = todo[--n];
        if (fs::gone(t.dir) || !fs::list(t.dir)) continue;
        int nf = 0;
        {
            MutexGuard tree(fs::treeLock());
            for (fs::Node* c = t.dir->firstChild; c; c = c->nextSibling) {
                if (c->name[0] == '.' || (t.depth == 0 && !strcmp(c->name, "linux"))) continue;
                if (c->isDir) { if (t.depth < MAX_DEPTH && n < STACK) todo[n++] = { c, t.depth + 1 }; }
                else if (nf < 1024 && media::isAudioName(c->name)) files[nf++] = c;
            }
        }
        for (int i = 0; i < nf && !g_forget; ++i) if (!fs::gone(files[i])) addSong(files[i]);
    }
}

[[noreturn]] void searchThread() {
    for (;;) {
        if (g_forget) { g_count = 0; g_quiet = false; g_searching = false; g_forget = false; }
        if (!g_searching) { sched::nap(200); continue; }
        // Сначала то, что известно с прошлых раз, потом молча досматриваем диски.
        static musiccache::Entry e;
        fs::Node* f = nullptr;
        for (int i = 0; !g_forget && musiccache::next(i, e, f);) { addSong(f); g_quiet = true; }
        if (fs::Node* m = userDir("Музыка")) walk(m);
        if (fs::Node* m = fs::lookup("/Музыка", nullptr)) if (m->isDir) walk(m);
        for (int i = 0; i < mount::count(); ++i) {
            const mount::Mounted* m = mount::at(i);
            if (m && m->used && m->root && m->removable && !m->remote) walk(m->root);
        }
        if (!g_forget) { musiccache::save(); g_searching = false; }
    }
}

void number(char* d, int v, int digits) { for (int i = digits - 1; i >= 0; --i, v /= 10) d[i] = static_cast<char>('0' + v % 10); d[digits] = 0; }
void clock(char* d, u64 ms) {
    const int s = static_cast<int>(ms / 1000);
    number(d, s / 60 % 1000, s >= 6000 ? 3 : 2);
    int k = s >= 6000 ? 3 : 2;
    d[k++] = ':';
    number(d + k, s % 60, 2);
}

u8 heatColor(float v) { return v > 0.8f ? LRED : v > 0.55f ? YELLOW : LGREEN; }
}

void TextPlayer::open() {
    waiting_ = g_forget;                         // прежний список ещё не убран
    if (waiting_) return;
    if (!g_songs) g_songs = static_cast<Song*>(allocBytes(sizeof(Song) * MAX_SONGS));
    if (!g_songs) { copy(note_, "Не хватает памяти под список", sizeof(note_)); return; }
    if (!g_thread) {
        const int id = sched::create(searchThread, 128 * 1024);
        if (id < 0) { copy(note_, "Поиск музыки не запустился", sizeof(note_)); return; }
        sched::setName(id, "Поиск музыки");
        sched::setAnyCpu(id);
        g_thread = true;
    }
    const u32 now = mountsNow();
    if (now != g_mounts || !g_count) { g_mounts = now; g_searching = true; }
}

namespace { TextPlayer* g_me = nullptr; }

void TextPlayer::start(int i) {
    if (i < 0 || i >= g_count) return;
    g_me = this;                                 // экран один и живёт всегда
    note_[0] = 0;
    playing_ = i;
    fs::Node* f = fs::lookup(g_songs[i].path, nullptr);
    if (!f) copy(note_, "Файла уже нет", sizeof(note_));
    else if (!player::play(f)) copy(note_, player::lastError(), sizeof(note_));
    else player::setStep([](int dir) { g_me->step(dir); });
}

void TextPlayer::forget() {
    player::stop();
    playing_ = -1; sel_ = top_ = 0;
    note_[0] = 0;
    g_mounts = 0;
    if (g_thread) g_forget = true;
}

void TextPlayer::step(int dir) {
    if (!g_count) return;
    int next = shuffle_ ? static_cast<int>(rnd() % static_cast<u32>(g_count)) : playing_ + dir;
    if (next < 0) next = g_count - 1;
    if (next >= g_count) next = 0;
    start(next);
    sel_ = next;
}

void TextPlayer::playFile(fs::Node* f) {
    open();
    char path[PATH];
    fs::pathOf(f, path, PATH);
    const int i = g_songs ? indexOf(path) : -1;
    if (i >= 0) { sel_ = i; start(i); return; }
    playing_ = -1;
    note_[0] = 0;
    if (!player::play(f)) copy(note_, player::lastError(), sizeof(note_));
}

void TextPlayer::seekBy(int ms) {
    if (!player::active()) return;
    const i64 at = static_cast<i64>(player::posMs()) + ms, end = static_cast<i64>(player::durMs());
    if (end && at >= end) { step(1); return; }
    player::seekMs(at > 0 ? static_cast<u64>(at) : 0);
}

void TextPlayer::volumeBy(int d) {
    const int v = imax(0, imin(volumeCap(), audio::volume() + d));
    audio::setVolume(v);
    setCfgInt("sound.volume", v);
}

void TextPlayer::tick() {
    if (waiting_) open();
    player::pump();
    if (player::takeFinished()) step(1);
}

const char* TextPlayer::keysHint() const {
    return "Enter играть  Пробел пауза  Влево/Вправо 5 с  N/P трек  +/- громкость  V вид  F весь экран  S вразброс";
}

bool TextPlayer::key(const ui::KeyEvent& e) {
    using namespace keyboard;
    const int page = imax(1, listH_ - 1);
    switch (e.key) {
        case K_ESC: if (full_) { full_ = false; return true; } return false;
        case K_UP: --sel_; break;
        case K_DOWN: ++sel_; break;
        case K_PGUP: sel_ -= page; break;
        case K_PGDN: sel_ += page; break;
        case K_HOME: sel_ = 0; break;
        case K_END: sel_ = g_count - 1; break;
        case K_ENTER: start(sel_); break;
        case K_SPACE: case K_PLAY: if (player::active()) player::pause(!player::paused()); else start(sel_); break;
        case K_STOPMEDIA: player::stop(); break;
        case K_LEFT: seekBy(-5000); break;
        case K_RIGHT: seekBy(5000); break;
        case K_NEXT: case 'n': step(1); break;
        case K_PREV: case 'p': step(-1); break;
        case K_VOLUP: case '+': case '=': volumeBy(5); break;
        case K_VOLDOWN: case '-': volumeBy(-5); break;
        case K_MUTE: case 'm': audio::setMuted(!audio::muted()); break;
        case K_TAB: case 'v': look_ = (look_ + 1) % LOOKS; break;
        case 'f': full_ = !full_; break;
        case 's': shuffle_ = !shuffle_; break;
        default: break;
    }
    sel_ = imax(0, imin(g_count - 1, sel_));
    return true;
}

void TextPlayer::wheel(int dz) { sel_ = imax(0, imin(g_count - 1, sel_ + (dz > 0 ? -3 : 3))); }

void TextPlayer::click(int col, int row, bool dbl) {
    if (row == barR_ && col >= barC_ && col < barC_ + barW_ && player::active()) {
        player::seekMs(player::durMs() * static_cast<u64>(col - barC_) / static_cast<u64>(barW_));
        return;
    }
    if (full_ || row < listR_ || row >= listR_ + listH_) { if (row > 0) look_ = (look_ + 1) % LOOKS; return; }
    const int i = top_ + row - listR_;
    if (i >= g_count) return;
    sel_ = i;
    if (dbl) start(i);
}

// --- рисование ------------------------------------------------------------

float TextPlayer::bandAt(int i, int n) const {
    const int a = i * BANDS / n, b = imax(a + 1, (i + 1) * BANDS / n);
    float v = 0;
    for (int k = a; k < b && k < BANDS; ++k) if (spec_.level[k] > v) v = spec_.level[k];
    return v;
}

void TextPlayer::advance() {
    const bool on = player::active() && !player::paused();
    spec_.update(on);
    float sum = 0;
    for (float v : spec_.level) sum += v;
    loud_ = sum / BANDS;
    hold_ = loud_ > hold_ ? loud_ : hold_ - 0.008f > 0 ? hold_ - 0.008f : 0;
    memmove(fall_[1], fall_[0], sizeof(fall_) - sizeof(fall_[0]));
    for (int i = 0; i < BANDS; ++i) fall_[0][i] = static_cast<u8>(spec_.level[i] * 255);
}

void TextPlayer::paint(Grid& g, int c, int r, int w, int h) {
    advance();
    if (full_) { paintLook(g, c, r, w, h - 3); paintDeck(g, c, r + h - 3, w); listH_ = 0; return; }
    const int look = imax(6, (h - 3) / 2);
    paintLook(g, c, r, w, look);
    paintDeck(g, c, r + look, w);
    paintList(g, c, r + look + 3, w, h - look - 3);
}

void TextPlayer::paintDeck(Grid& g, int c, int r, int w) {
    g.fill(c, r, w, 3, BLUE);
    fs::Node* cur = player::current();
    const Song* s = cur && playing_ >= 0 && playing_ < g_count ? &g_songs[playing_] : nullptr;
    char line[256];
    if (note_[0]) copy(line, note_, sizeof(line));
    else if (!cur) copy(line, "Выберите трек и нажмите Enter", sizeof(line));
    else {
        copy(line, s ? s->title : cur->name, sizeof(line));
        if (s && s->artist[0]) { const int k = static_cast<int>(strlen(line)); copy(line + k, " - ", 4); copy(line + k + 3, s->artist, static_cast<int>(sizeof(line)) - k - 3); }
    }
    g.text(c + 1, r, !cur ? "[ ]" : player::paused() ? "[=]" : "[>]", LGREEN, BLUE);
    g.text(c + 5, r, line, note_[0] ? LRED : WHITE, BLUE, w - 6);

    char a[12], b[12];
    clock(a, player::posMs()); clock(b, player::durMs());
    g.text(c + 1, r + 1, a, YELLOW, BLUE);
    const int bw = cpCount(b);
    g.text(c + w - 1 - bw, r + 1, b, YELLOW, BLUE);
    barR_ = r + 1; barC_ = c + 2 + cpCount(a); barW_ = imax(1, w - 4 - bw - cpCount(a));
    const u64 dur = player::durMs();
    const int at = dur ? static_cast<int>(player::posMs() * static_cast<u64>(barW_) / dur) : 0;
    for (int i = 0; i < barW_; ++i) put(barC_ + i, r + 1, i < at ? FULL_BLOCK : 0x2591, i < at ? LCYAN : CYAN, BLUE);

    static const char* const NAMES[LOOKS] = { "спектр", "осциллограф", "водопад", "огонь", "космос", "индикатор" };
    g.text(c + 1, r + 2, player::format(), LCYAN, BLUE, imax(0, w - 48));
    char vol[8];
    number(vol, audio::volume(), 3);
    int x = c + w - 46;
    g.text(x, r + 2, audio::muted() ? "без звука" : "громкость", GRAY, BLUE);
    if (!audio::muted()) g.text(x + 10, r + 2, vol, WHITE, BLUE);
    g.text(x + 15, r + 2, "вид", GRAY, BLUE);
    g.text(x + 19, r + 2, NAMES[look_], WHITE, BLUE);
    if (shuffle_) g.text(x + 33, r + 2, "вразброс", LGREEN, BLUE);
}

void TextPlayer::paintList(Grid& g, int c, int r, int w, int h) {
    const int n = g_count;
    char title[80] = "Музыка: ";
    int k = static_cast<int>(strlen(title));
    char num[8];
    number(num, n, n > 999 ? 4 : n > 99 ? 3 : n > 9 ? 2 : 1);
    copy(title + k, num, 8);
    if (g_searching && !g_quiet) copy(title + strlen(title), ", ищу ещё", 32);
    g.box(c, r, w, h, LCYAN, BLUE, true, title);
    listR_ = r + 1; listH_ = imax(0, h - 2);
    if (!n) {
        g.text(c + 2, r + 2, g_searching ? "Читаю папку Музыка и флешки..." : "Музыки нет. Положите MP3, FLAC, OGG, M4A или WAV в папку Музыка или вставьте флешку.", GRAY, BLUE, w - 4);
        return;
    }
    sel_ = imax(0, imin(n - 1, sel_));
    if (sel_ < top_) top_ = sel_;
    if (sel_ >= top_ + listH_) top_ = sel_ - listH_ + 1;
    top_ = imax(0, imin(top_, imax(0, n - listH_)));
    const int artist = w >= 70 ? w / 3 : 0, name = w - 4 - artist - 7;
    for (int i = 0; i < listH_ && top_ + i < n; ++i) {
        const Song& s = g_songs[top_ + i];
        const bool on = top_ + i == sel_, now = top_ + i == playing_ && player::active();
        const u8 bg = on ? CYAN : BLUE, fg = on ? BLACK : now ? YELLOW : WHITE;
        g.fill(c + 1, listR_ + i, w - 2, 1, bg);
        g.text(c + 1, listR_ + i, now ? ">" : " ", fg, bg);
        g.text(c + 2, listR_ + i, s.title, fg, bg, name);
        if (artist) g.text(c + 3 + name, listR_ + i, s.artist, on ? BLACK : LCYAN, bg, artist - 1);
        char t[12];
        clock(t, s.ms);
        if (s.ms) g.text(c + w - 2 - cpCount(t), listR_ + i, t, fg, bg);
    }
}

void TextPlayer::paintLook(Grid& g, int c, int r, int w, int h) {
    g.fill(c, r, w, h, BLACK);
    w = imin(w, MAX_W); h = imin(h, MAX_H);
    switch (look_) {
        case L_BARS: bars(c, r, w, h); break;
        case L_SCOPE: scope(c, r, w, h); break;
        case L_FALL: waterfall(c, r, w, h); break;
        case L_FIRE: fire(c, r, w, h); break;
        case L_STARS: stars(c, r, w, h); break;
        default: meter(g, c, r, w, h); break;
    }
}

// Столбики с задержкой пиков. Полублоки дают двойную точность по высоте.
void TextPlayer::bars(int c, int r, int w, int h) {
    const int n = imin(BANDS, w / 2), each = w / n, x0 = c + (w - each * n) / 2;
    for (int i = 0; i < n; ++i) {
        const int half = static_cast<int>(bandAt(i, n) * static_cast<float>(h * 2));
        float top = 0;
        for (int k = i * BANDS / n; k < imax(i * BANDS / n + 1, (i + 1) * BANDS / n); ++k) if (spec_.peak[k] > top) top = spec_.peak[k];
        const int peak = static_cast<int>(top * static_cast<float>(h - 1));
        for (int x = x0 + i * each; x < x0 + (i + 1) * each - 1; ++x) {
            for (int y = 0; y < (half + 1) / 2; ++y)
                put(x, r + h - 1 - y, y * 2 + 1 < half ? FULL_BLOCK : LOWER_HALF, heatColor(static_cast<float>(y) / static_cast<float>(h)), BLACK);
            if (top > 0.02f && peak >= (half + 1) / 2) put(x, r + h - 1 - peak, 0x2500, GRAY, BLACK);
        }
    }
}

void TextPlayer::scope(int c, int r, int w, int h) {
    static i16 wave[1024];
    const bool on = player::active() && !player::paused();
    if (on) audio::streamScope(wave, 1024); else memset(wave, 0, sizeof(wave));
    for (int x = 0; x < w; ++x) put(c + x, r + h / 2, 0x2500, DGRAY, BLACK);
    // Начинаем с перехода через ноль вверх: картинка стоит на месте.
    int from = 0;
    while (from < 1023 - 512 && !(wave[from] <= 0 && wave[from + 1] > 0)) ++from;
    // Тихая музыка тоже видна: масштаб идёт за громкостью, но шум тишины не раздуваем.
    int top = 2500;
    for (int i = 0; i < 512; ++i) { const int a = wave[from + i] < 0 ? -wave[from + i] : wave[from + i]; if (a > top) top = a; }
    scale_ = top > scale_ ? top : scale_ - (scale_ - top) / 24;
    int prev = -1;
    for (int x = 0; x < w; ++x) {
        const int v = wave[from + x * 512 / w];
        const int y = imax(0, imin(h * 2 - 1, h - v * h / scale_));
        const int a = prev < 0 ? y : imin(prev, y), b = prev < 0 ? y : imax(prev, y);
        for (int cell = a / 2; cell <= b / 2; ++cell) {
            const bool up = a <= cell * 2 && b >= cell * 2, low = a <= cell * 2 + 1 && b >= cell * 2 + 1;
            put(c + x, r + cell, up && low ? FULL_BLOCK : up ? UPPER_HALF : LOWER_HALF, LGREEN, BLACK);
        }
        prev = y;
    }
}

// Спектр во времени: свежая строка сверху.
void TextPlayer::waterfall(int c, int r, int w, int h) {
    static const u8 HUE[] = { BLUE, LBLUE, LCYAN, LGREEN, YELLOW, LRED, WHITE };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int v = fall_[y][x * BANDS / w];
            if (v < 12) continue;
            put(c + x, r + y, SHADES[1 + (v % 37) * 4 / 37], HUE[imin(6, v / 37)], v < 74 ? BLACK : HUE[imin(6, v / 37 - 1)]);
        }
}

// Огонь из DOS: жар снизу задаёт спектр, вверх он расползается и гаснет.
void TextPlayer::fire(int c, int r, int w, int h) {
    static const u8 FLAME[] = { BLACK, RED, RED, LRED, LRED, BROWN, YELLOW, YELLOW, WHITE };
    for (int x = 0; x < w; ++x) {
        const float v = bandAt(x * BANDS / w, BANDS);
        heat_[h - 1][x] = static_cast<u8>(imin(255, static_cast<int>(v * 300) * static_cast<int>(60 + rnd() % 40) / 100));
    }
    const int cool = imax(2, 200 / h);
    for (int y = 0; y < h - 1; ++y)
        for (int x = 0; x < w; ++x) {
            const int l = heat_[y + 1][imax(0, x - 1)], m = heat_[y + 1][x], q = heat_[y + 1][imin(w - 1, x + 1)];
            const int v = (l + 2 * m + q) / 4 - static_cast<int>(rnd() % static_cast<u32>(cool * 2));
            heat_[y][x] = static_cast<u8>(imax(0, v));
        }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int v = heat_[y][x];
            if (v < 8) continue;
            const int k = v * 8 / 255;
            put(c + x, r + y, SHADES[1 + (v * 32 / 255) % 4], FLAME[imin(8, k + 1)], FLAME[k]);
        }
}

// Полёт сквозь звёзды, быстрее на басах.
void TextPlayer::stars(int c, int r, int w, int h) {
    const float speed = 0.004f + (spec_.level[1] + spec_.level[2] + spec_.level[3]) * 0.02f;
    for (Star& s : star_) {
        s.z -= speed;
        if (s.z <= 0.05f) {
            s.x = static_cast<float>(rnd() % 2000) / 1000.0f - 1.0f;
            s.y = static_cast<float>(rnd() % 2000) / 1000.0f - 1.0f;
            s.z = 0.2f + static_cast<float>(rnd() % 800) / 1000.0f;
        }
        const int x = w / 2 + static_cast<int>(s.x / s.z * static_cast<float>(w) * 0.4f);
        const int y = h / 2 + static_cast<int>(s.y / s.z * static_cast<float>(h) * 0.4f);
        if (x < 0 || y < 0 || x >= w || y >= h) { s.z = 0; continue; }
        put(c + x, r + y, s.z < 0.3f ? 0x2588 : s.z < 0.6f ? '*' : '.', s.z < 0.3f ? WHITE : s.z < 0.6f ? LCYAN : DGRAY, BLACK);
    }
}

// Лампочки уровня: общий, низкие, средние, высокие.
void TextPlayer::meter(Grid& g, int c, int r, int w, int h) {
    static const char* const NAMES[] = { "Уровень", "Низкие ", "Средние", "Высокие" };
    const float part = BANDS / 3.0f;
    const int bw = w - 12, gap = h >= 9 ? 2 : 1, y0 = r + imax(0, (h - 4 * gap) / 2);
    for (int i = 0; i < 4 && y0 + i * gap < r + h; ++i) {
        float v = loud_, top = hold_;
        if (i) {
            v = 0; top = 0;
            for (int k = static_cast<int>(part * static_cast<float>(i - 1)); k < static_cast<int>(part * static_cast<float>(i)); ++k) {
                v = spec_.level[k] > v ? spec_.level[k] : v;
                top = spec_.peak[k] > top ? spec_.peak[k] : top;
            }
        }
        const int y = y0 + i * gap, on = static_cast<int>(v * static_cast<float>(bw)), mark = static_cast<int>(top * static_cast<float>(bw - 1));
        g.text(c + 1, y, NAMES[i], GRAY, BLACK);
        for (int x = 0; x < bw; ++x) {
            const u8 col = heatColor(static_cast<float>(x) / static_cast<float>(bw));
            put(c + 10 + x, y, x < on || (x == mark && mark) ? 0x25A0 : 0x00B7, x < on || (x == mark && mark) ? col : DGRAY, BLACK);
        }
    }
}
}
