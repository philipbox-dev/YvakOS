// ЫвакОС - цветные эмодзи из kernel/assets/emoji.bin (tools/genemoji.py).
#include "emoji.hpp"
#include "gfx.hpp"
#include "image.hpp"
#include "text.hpp"

extern "C" const unsigned char yvak_emoji_start[];
extern "C" const unsigned char yvak_emoji_end[];

namespace yvak::ui {
namespace {
constexpr int MAX_SEQ = 8, CACHE = 512;
constexpr u32 ZWJ = 0x200D, VS16 = 0xFE0F, KEYCAP = 0x20E3;
constexpr u32 RI_FIRST = 0x1F1E6, RI_LAST = 0x1F1FF, TONE_FIRST = 0x1F3FB, TONE_LAST = 0x1F3FF;
constexpr u32 MIN_EMOJI = 0x203C;

struct Rec { u32 key, off, size; };
struct Cached { int index, size; Surface s; };
Cached g_cache[CACHE];
int g_nextSlot = 0;

const Rec* table() { return (const Rec*)(yvak_emoji_start + 8); }
int count() { return (int)*(const u32*)(yvak_emoji_start + 4); }

bool isTone(u32 c) { return c >= TONE_FIRST && c <= TONE_LAST; }
bool isRegional(u32 c) { return c >= RI_FIRST && c <= RI_LAST; }

u32 hashStep(u32 h, u32 c) { return (h ^ c) * 16777619u; }

int findKey(u32 key) {
    int lo = 0, hi = count() - 1;
    const Rec* t = table();
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        if (t[mid].key == key) return mid;
        if (t[mid].key < key) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

int decodeCp(const char* s, int len, u32& cp) { return len > 0 ? utf8Decode(s, len, cp) : 0; }
}

int emojiMatch(const char* s, int len, int& index) {
    // Все эмодзи начинаются с E2 и старше: латиница и кириллица сюда не заходят.
    if (len <= 0 || (u8)s[0] < 0xE2) return 0;
    u32 first;
    int n = decodeCp(s, len, first);
    if (first == VS16 || first == ZWJ || first == KEYCAP || isTone(first)) { index = -1; return n; }
    if (first < MIN_EMOJI) return 0;
    u32 h = hashStep(2166136261u, first), best = h;
    int bestLen = n, at = n;
    if (isRegional(first)) {
        u32 c;
        int m = decodeCp(s + at, len - at, c);
        if (m && isRegional(c)) { best = hashStep(h, c); bestLen = at + m; }
    } else {
        for (int i = 0; i < MAX_SEQ && at < len; ++i) {
            u32 c;
            int m = decodeCp(s + at, len - at, c);
            if (c == VS16 || isTone(c)) { at += m; bestLen = at; best = h; continue; }
            if (c != ZWJ) break;
            u32 next;
            int k = decodeCp(s + at + m, len - at - m, next);
            if (!k) break;
            h = hashStep(h, ZWJ);
            h = hashStep(h, next);
            at += m + k;
            // Не всякая склейка есть в шрифте: тогда рисуем то, что совпало раньше,
            // а остаток строки пойдёт следующими знаками.
            if (findKey(h) >= 0) { best = h; bestLen = at; }
        }
    }
    int i = findKey(best);
    if (i < 0) return 0;
    index = i;
    return bestLen;
}

int emojiAdvance64(int fontSize) { return (fontSize + fontSize / 4) * 64; }

void emojiDraw(Painter& p, int index, Rect dst) {
    if (index < 0 || index >= count()) return;
    for (Cached& c : g_cache)
        if (c.s.px && c.index == index && c.size == dst.w) { p.blit(c.s, dst.x, dst.y); return; }
    const Rec& r = table()[index];
    Surface full;
    if (!decodeImage(yvak_emoji_start + r.off, r.size, full)) return;
    Cached& c = g_cache[g_nextSlot];
    g_nextSlot = (g_nextSlot + 1) % CACHE;
    c.s.release();
    if (c.s.alloc(dst.w, dst.w)) {
        c.index = index;
        c.size = dst.w;
        c.s.clear(0);
        scaleInto(full, c.s, true);
        p.blit(c.s, dst.x, dst.y);
    }
    full.release();
}
}
