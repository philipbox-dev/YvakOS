// ЫвакОС - запасной шрифт (см. unifont.hpp, формат описан в tools/genunifont.py).
#include "unifont.hpp"

#include "packed.hpp"
extern "C" const unsigned char yvak_unifont_start[] __attribute__((weak));
extern "C" const unsigned char yvak_unifont_end[] __attribute__((weak));

namespace yvak::ui::unifont {
namespace {
constexpr u32 WIDE = 0x80000000u;
constexpr int CELL_H = 16, CELL_ASC = 14;   // у Unifont базовая линия на 14-й строке
constexpr int MAX_PX = 64;                  // крупнее не растим: на заголовках хватает
constexpr int SLOTS = 512;
constexpr int SUB = 4;                      // подвыборка 4x4 на точку для сглаживания

const u8* g_data = nullptr;
u32 g_count = 0;

struct Slot { u32 cp; int size; Glyph g; u8 bmp[MAX_PX * MAX_PX]; };
Slot* g_slots = nullptr;

bool ready() {
    if (g_data) return g_count != 0;
    if (!yvak_unifont_start || yvak_unifont_end - yvak_unifont_start < 8) return false;
    u64 size = 0;
    const u8* d = unpackAsset(yvak_unifont_start, yvak_unifont_end, size);
    if (!d) return false;
    setData(d, size);
    return g_count != 0;
}

const u32* entry(u32 cp) {
    if (!ready()) return nullptr;
    const u32* idx = (const u32*)(g_data + 8);
    u32 lo = 0, hi = g_count;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2, c = idx[mid * 2] & ~WIDE;
        if (c == cp) return idx + mid * 2;
        if (c < cp) lo = mid + 1; else hi = mid;
    }
    return nullptr;
}

// Кегль основного шрифта примерно равен высоте заглавной, делённой на 0,72; у Unifont
// заглавная в 10 строк. Отсюда множитель size / 14 в 1/16 долях точки.
int scale16(int size) {
    int s = size * 16 / 14;
    return s < 8 ? 8 : s > MAX_PX ? MAX_PX : s;
}

bool srcBit(const u8* rows, int wide, int x, int y) {
    const u8* r = rows + y * (wide ? 2 : 1);
    return (r[x >> 3] >> (7 - (x & 7))) & 1;
}

void render(const u8* rows, int wide, int s16, Slot& sl) {
    int sw = wide ? 16 : 8;
    int w = (sw * s16 + 8) / 16, h = (CELL_H * s16 + 8) / 16;
    if (w > MAX_PX) w = MAX_PX;
    if (h > MAX_PX) h = MAX_PX;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int hit = 0;
            for (int j = 0; j < SUB; ++j)
                for (int i = 0; i < SUB; ++i) {
                    int sx = ((x * SUB + i) * 16 + 8) / (s16 * SUB), sy = ((y * SUB + j) * 16 + 8) / (s16 * SUB);
                    if (sx < sw && sy < CELL_H && srcBit(rows, wide, sx, sy)) ++hit;
                }
            sl.bmp[y * w + x] = (u8)(hit * 255 / (SUB * SUB));
        }
    sl.g.bmp = sl.bmp;
    sl.g.w = w; sl.g.h = h;
    sl.g.bx = 0;
    sl.g.by = (CELL_ASC * s16 + 8) / 16;
    sl.g.adv64 = w * 64;
}
}

void setData(const u8* data, u64 size) {
    g_data = data;
    g_count = 0;
    if (!data || size < 8 || data[0] != 'Y' || data[1] != 'K' || data[2] != 'U' || data[3] != 'F') return;
    u32 n = *(const u32*)(data + 4);
    if (8 + (u64)n * 8 > size) return;
    g_count = n;
}

bool has(u32 cp) { return entry(cp) != nullptr; }

bool advance64(int size, u32 cp, int& adv) {
    const u32* e = entry(cp);
    if (!e) return false;
    adv = (((e[0] & WIDE) ? 16 : 8) * scale16(size) + 8) / 16 * 64;
    return true;
}

bool glyph(int size, u32 cp, Glyph& out) {
    const u32* e = entry(cp);
    if (!e) return false;
    if (!g_slots) {
        g_slots = (Slot*)allocBytes(sizeof(Slot) * SLOTS);
        if (!g_slots) return false;
        for (int i = 0; i < SLOTS; ++i) g_slots[i].size = -1;
    }
    Slot& sl = g_slots[(cp * 31u + (u32)size * 7u) % SLOTS];
    if (sl.cp != cp || sl.size != size) {
        sl.cp = cp; sl.size = size;
        render(g_data + e[1], (e[0] & WIDE) != 0, scale16(size), sl);
    }
    out = sl.g;
    return true;
}
}
