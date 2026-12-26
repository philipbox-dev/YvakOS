// ЫвакОС - знакогенератор текстового режима. Шрифт PSF2 8x16 из kernel/assets.
#include "textvideo.hpp"
#include "../framebuffer.hpp"
#include "../mem/pmm.hpp"
#include "../sched/sched.hpp"
#include "../cpu/pit.hpp"
#include "../profile.hpp"
#include "../version.hpp"

extern "C" const yvak::u8 yvak_vgafont_start[];
extern "C" const yvak::u8 yvak_vgafont_end[];

namespace yvak::desk::tvideo {
namespace {
constexpr int MAX_COLS = 256, MAX_ROWS = 128;
constexpr int GW = 8, GH = 16;
constexpr int MIN_COLS = 80, MIN_ROWS = 25;
constexpr u32 PSF2_MAGIC = 0x864AB572;
constexpr u32 PSF2_HAS_UNICODE = 1;

const u32 EGA[16] = {
    0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
    0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF,
};

struct Psf2 { u32 magic, version, headerSize, flags, count, charSize, height, width; };

const u8* g_glyphs = nullptr;
u32 g_count = 0;
// Символ Unicode -> номер глифа. Кириллица, псевдографика и ASCII все ниже 0x2600.
constexpr u32 MAP_MAX = 0x2600;
u16 g_map[MAP_MAX];
u16 g_unknown = '?';

Cell g_cells[MAX_ROWS][MAX_COLS];
Cell g_shown[MAX_ROWS][MAX_COLS];
bool g_valid[MAX_ROWS][MAX_COLS];
int g_cols = 80, g_rows = 25, g_scale = 1, g_x0 = 0, g_y0 = 0;
int g_mc = -1, g_mr = -1;
u32 g_packed[16];

// Таблица Unicode в хвосте PSF2: на каждый глиф строка UTF-8, конец - байт 0xFF,
// 0xFE начинает последовательности из нескольких символов (их пропускаем).
void parseUnicode(const u8* p, const u8* end) {
    for (u32 g = 0; g < g_count && p < end; ++g) {
        bool seq = false;
        while (p < end && *p != 0xFF) {
            if (*p == 0xFE) { seq = true; ++p; continue; }
            u32 cp = 0;
            int n = 1;
            u8 b = *p;
            if (b < 0x80) cp = b;
            else if ((b & 0xE0) == 0xC0) { cp = b & 0x1F; n = 2; }
            else if ((b & 0xF0) == 0xE0) { cp = b & 0x0F; n = 3; }
            else { cp = b & 0x07; n = 4; }
            for (int i = 1; i < n && p + i < end; ++i) cp = (cp << 6) | (p[i] & 0x3F);
            p += n;
            if (!seq && cp < MAP_MAX && !g_map[cp]) g_map[cp] = static_cast<u16>(g);
        }
        ++p;
    }
}

const u8* glyphOf(u32 cp) {
    u16 g = cp < MAP_MAX ? g_map[cp] : 0;
    if (!g && cp != 0 && cp != ' ') g = g_unknown;
    if (cp == ' ' || cp == 0) g = g_map[' '];
    return g_glyphs + static_cast<u64>(g < g_count ? g : 0) * GH;
}

void drawCell(int c, int r, const Cell& cl, bool inverse) {
    u32 fg = g_packed[(inverse ? cl.bg : cl.fg) & 15], bg = g_packed[(inverse ? cl.fg : cl.bg) & 15];
    const u8* gl = glyphOf(cl.cp);
    int px = g_x0 + c * GW * g_scale, py = g_y0 + r * GH * g_scale;
    for (int y = 0; y < GH; ++y) {
        u8 bits = gl[y];
        for (int sy = 0; sy < g_scale; ++sy) {
            u32* row = fb::rowPtr(py + y * g_scale + sy) + px;
            for (int x = 0; x < GW; ++x) {
                u32 v = (bits & (0x80 >> x)) ? fg : bg;
                for (int sx = 0; sx < g_scale; ++sx) *row++ = v;
            }
        }
    }
}
}

bool init() {
    const auto* h = reinterpret_cast<const Psf2*>(yvak_vgafont_start);
    if (h->magic != PSF2_MAGIC || h->width != GW || h->height != GH || h->charSize != GH) return false;
    g_glyphs = yvak_vgafont_start + h->headerSize;
    g_count = h->count;
    for (u32 i = 0; i < MAP_MAX; ++i) g_map[i] = 0;
    if (h->flags & PSF2_HAS_UNICODE) parseUnicode(g_glyphs + static_cast<u64>(g_count) * GH, yvak_vgafont_end);
    else for (u32 i = 0; i < 128 && i < g_count; ++i) g_map[i] = static_cast<u16>(i);
    if (g_map['?']) g_unknown = g_map['?'];

    const fb::Framebuffer& f = fb::get();
    int W = static_cast<int>(f.width), H = static_cast<int>(f.height);
    g_scale = 1;
    for (int s = 4; s > 1; --s) if (W / (GW * s) >= MIN_COLS && H / (GH * s) >= MIN_ROWS) { g_scale = s; break; }
    g_cols = W / (GW * g_scale); if (g_cols > MAX_COLS) g_cols = MAX_COLS;
    g_rows = H / (GH * g_scale); if (g_rows > MAX_ROWS) g_rows = MAX_ROWS;
    // Остаток по краям - чёрная рамка, как бордюр у настоящего монитора.
    g_x0 = (W - g_cols * GW * g_scale) / 2;
    g_y0 = (H - g_rows * GH * g_scale) / 2;
    for (int i = 0; i < 16; ++i) g_packed[i] = fb::packHex(EGA[i]);
    fb::fillRect(0, 0, static_cast<u64>(W), static_cast<u64>(H), g_packed[BLACK]);
    for (int r = 0; r < g_rows; ++r) for (int c = 0; c < g_cols; ++c) { g_cells[r][c] = { ' ', GRAY, BLACK }; g_valid[r][c] = false; }
    fb::markDirtyAll();
    fb::present();
    return true;
}

int cols() { return g_cols; }
int rows() { return g_rows; }
int scale() { return g_scale; }

void put(int c, int r, u32 cp, u8 fg, u8 bg) {
    if (c < 0 || r < 0 || c >= g_cols || r >= g_rows) return;
    g_cells[r][c] = { cp, fg, bg };
}

Cell get(int c, int r) {
    if (c < 0 || r < 0 || c >= g_cols || r >= g_rows) return { ' ', GRAY, BLACK };
    return g_cells[r][c];
}

void clear(u8 bg) {
    for (int r = 0; r < g_rows; ++r) for (int c = 0; c < g_cols; ++c) g_cells[r][c] = { ' ', GRAY, bg };
}

void setMouseCell(int c, int r) {
    if (g_mr >= 0 && g_mr < g_rows && g_mc >= 0 && g_mc < g_cols) g_valid[g_mr][g_mc] = false;
    g_mc = c; g_mr = r;
    if (g_mr >= 0 && g_mr < g_rows && g_mc >= 0 && g_mc < g_cols) g_valid[g_mr][g_mc] = false;
}

void flush() {
    bool any = false;
    for (int r = 0; r < g_rows; ++r)
        for (int c = 0; c < g_cols; ++c) {
            const Cell& a = g_cells[r][c];
            Cell& b = g_shown[r][c];
            bool mouse = r == g_mr && c == g_mc;
            if (g_valid[r][c] && !mouse && a.cp == b.cp && a.fg == b.fg && a.bg == b.bg) continue;
            drawCell(c, r, a, mouse);
            b = a;
            g_valid[r][c] = !mouse;
            fb::markDirty(static_cast<u64>(g_x0 + c * GW * g_scale), static_cast<u64>(g_y0 + r * GH * g_scale),
                          static_cast<u64>(GW * g_scale), static_cast<u64>(GH * g_scale));
            any = true;
        }
    if (any) fb::present();
}

namespace {
bool g_booting = false;
int g_bootRow = 0;
char g_lastStage[64] = "";
int g_spin = 0;

bool sameStage(const char* a) {
    int i = 0;
    for (; a[i] && i < 63; ++i) if (a[i] != g_lastStage[i]) return false;
    return g_lastStage[i] == 0;
}

void putText(int c, int r, const char* s, u8 fg, u8 bg) {
    for (int i = 0; s && s[i];) {
        u32 cp = static_cast<u8>(s[i]);
        int n = 1;
        if (cp >= 0xF0) { cp &= 0x07; n = 4; } else if (cp >= 0xE0) { cp &= 0x0F; n = 3; } else if (cp >= 0xC0) { cp &= 0x1F; n = 2; }
        for (int k = 1; k < n && s[i + k]; ++k) cp = (cp << 6) | (static_cast<u8>(s[i + k]) & 0x3F);
        i += n;
        put(c++, r, cp, fg, bg);
    }
}

void putNum(int c, int r, u64 v, u8 fg, u8 bg) {
    char t[24]; int k = 0;
    do { t[k++] = static_cast<char>('0' + v % 10); v /= 10; } while (v && k < 22);
    char o[24]; int n = 0; while (k) o[n++] = t[--k]; o[n] = 0;
    putText(c, r, o, fg, bg);
}

// Шапка как у BIOS: имя, версия, память. Всё, что знаем до драйверов.
void bootHeader() {
    clear(BLACK);
    putText(0, 0, profile::info().name, WHITE, BLACK);
    putText(0, 1, YVAK_VERSION_FULL "  (c) Ывак Inc.", GRAY, BLACK);
    putText(0, 3, "Память: ", GRAY, BLACK);
    u64 mb = pmm::totalBytes() >> 20;
    int digits = 1;
    for (u64 v = mb; v >= 10; v /= 10) ++digits;
    putNum(8, 3, mb, WHITE, BLACK);
    putText(8 + digits, 3, " МБ  ОК", GRAY, BLACK);
    g_bootRow = 5;
}

void bootBar(int percent) {
    int r = g_rows - 1, w = g_cols - 10;
    int fill = w * (percent < 0 ? 0 : percent > 100 ? 100 : percent) / 100;
    for (int c = 0; c < w; ++c) put(c, r, c < fill ? 0x2588 : 0x2591, c < fill ? LCYAN : DGRAY, BLACK);
    putText(w + 1, r, "      ", GRAY, BLACK);
    putNum(w + 2, r, static_cast<u64>(percent), WHITE, BLACK);
    putText(w + (percent >= 100 ? 5 : percent >= 10 ? 4 : 3), r, "%", WHITE, BLACK);
}
}

void bootStage(const char* stage, int percent) {
    // Тот же этап ещё раз (ждём флешку): не новая строка, а крутится значок в старой.
    if (g_booting && stage && sameStage(stage)) {
        static const u32 SPIN[4] = { '|', '/', '-', '\\' };
        put(g_cols - 8, g_bootRow - 1, SPIN[g_spin++ & 3], YELLOW, BLACK);
        bootBar(percent);
        flush();
        return;
    }
    if (!g_booting) {
        if (!init()) return;
        g_booting = true;
        bootHeader();
    } else if (g_bootRow > 5) {
        putText(g_cols - 12, g_bootRow - 1, "[ ГОТОВО ]", LGREEN, BLACK);
    }
    if (g_bootRow >= g_rows - 2) {
        // Экран кончился: сдвигаем этапы вверх, шапку не трогаем.
        for (int r = 5; r < g_rows - 3; ++r) for (int c = 0; c < g_cols; ++c) g_cells[r][c] = g_cells[r + 1][c];
        for (int c = 0; c < g_cols; ++c) g_cells[g_rows - 3][c] = { ' ', GRAY, BLACK };
        g_bootRow = g_rows - 3;
    }
    int k = 0;
    for (; stage && stage[k] && k < 63; ++k) g_lastStage[k] = stage[k];
    g_lastStage[k] = 0;
    putText(2, g_bootRow, stage, GRAY, BLACK);
    putText(g_cols - 12, g_bootRow, "[  ....  ]", BROWN, BLACK);
    ++g_bootRow;
    bootBar(percent);
    flush();
}

void bootFarewell(const char* title, const volatile bool* savingDone) {
    if (!g_cols) return;
    clear(BLACK);
    putText(0, 0, title, WHITE, BLACK);
    putText(0, 2, "Записываю файлы на диск...", GRAY, BLACK);
    flush();
    u64 t0 = pit::ticks();
    int dots = 0;
    while (savingDone && !*savingDone) {
        put(26 + dots % 20, 2, '.', GRAY, BLACK);
        if (++dots % 20 == 0) for (int c = 26; c < 46; ++c) put(c, 2, ' ', GRAY, BLACK);
        flush();
        sched::nap(200);
        if (pit::ticks() - t0 > 120000) break;   // две минуты: дальше ждать бессмысленно
    }
    putText(0, 3, "Готово. Можно выключать.", LGREEN, BLACK);
    flush();
}
}
