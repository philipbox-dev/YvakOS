// ЫвакОС - раскладки клавиатуры (см. layouts.hpp).
#include "layouts.hpp"

namespace yvak::keyboard::layouts {
namespace {
struct Pair { u8 dead; u16 base, result; };
#include "layouts_data.inc"
constexpr int COUNT = sizeof(ALL) / sizeof(ALL[0]);
constexpr int COMPOSES = sizeof(COMPOSE) / sizeof(COMPOSE[0]);
constexpr int CASE_PAIRS = sizeof(CASES) / sizeof(CASES[0]);
static_assert(sizeof(SPACING) / sizeof(SPACING[0]) == DEAD_LAST - DEAD_FIRST + 1);
constexpr u8 DIGIT_FIRST = 0x02, DIGIT_LAST = 0x0B;

int indexOf(u8 code) {
    for (int i = 0; i < KEYS; ++i) if (CODES[i] == code) return i;
    return -1;
}

u32 swapCase(u32 c) {
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c < 0x80) return c;
    for (int i = 0; i < CASE_PAIRS; ++i) {
        if (CASES[i][0] == c) return CASES[i][1];
        if (CASES[i][1] == c) return CASES[i][0];
    }
    return c;
}
}

int count() { return COUNT; }
const Layout& get(int i) { return ALL[i >= 0 && i < COUNT ? i : 0]; }

int find(const char* id, int len) {
    if (!id) return -1;
    if (len < 0) for (len = 0; id[len];) ++len;
    for (int i = 0; i < COUNT; ++i) {
        int k = 0;
        while (k < len && ALL[i].id[k] && ALL[i].id[k] == id[k]) ++k;
        if (k == len && !ALL[i].id[k]) return i;
    }
    return -1;
}

u32 symbol(const Layout& l, u8 code, int level, bool caps) {
    if (code == 0x39) return ' ';
    const int k = indexOf(code);
    if (k < 0) return 0;
    const bool likeShift = caps && (l.caps >> k & 1) && !(level & ALTGR);
    if (likeShift) level ^= SHIFTED;
    u32 c = l.at[k][level & 3];
    if (!c && (level & ALTGR)) c = l.at[k][level & SHIFTED];
    // Чешская ě и другие буквы на месте цифр: Shift даёт там цифру, а Caps - большую букву.
    return caps && !likeShift && !dead(c) ? swapCase(c) : c;
}

u16 shortcut(const Layout& l, u8 code, u16 us) {
    const int k = l.latin ? indexOf(code) : -1;
    if (k < 0) return us;
    const u16 c = l.at[k][PLAIN];
    if (c >= 'a' && c <= 'z') return c;
    if (c <= ' ' || c >= 0x7F) return us;
    // Верхний ряд французской раскладки печатает знаки, но Win+1 ждёт цифру.
    if (code >= DIGIT_FIRST && code <= DIGIT_LAST) return c >= '0' && c <= '9' ? c : us;
    return c;
}

u32 accent(u32 d) { return dead(d) ? SPACING[d - DEAD_FIRST][0] : d; }

u32 compose(u32 d, u32 cp, u32& first) {
    first = 0;
    if (!dead(d)) return cp;
    if (cp == ' ') return SPACING[d - DEAD_FIRST][0];
    if (cp == d) return SPACING[d - DEAD_FIRST][1];
    for (int i = 0; i < COMPOSES; ++i) if (COMPOSE[i].dead == d - DEAD_FIRST && COMPOSE[i].base == cp) return COMPOSE[i].result;
    first = SPACING[d - DEAD_FIRST][0];
    return dead(cp) ? SPACING[cp - DEAD_FIRST][0] : cp;
}

int parseList(const char* s, int* out, int max) {
    int n = 0;
    while (s && *s && n < max) {
        int len = 0;
        while (s[len] && s[len] != ',' && s[len] != ' ') ++len;
        const int i = len ? find(s, len) : -1;
        bool have = i < 0;
        for (int k = 0; k < n; ++k) have |= out[k] == i;
        if (!have) out[n++] = i;
        s += len;
        while (*s == ',' || *s == ' ') ++s;
    }
    return n;
}

void formatList(const int* list, int n, char* out, int cap) {
    int k = 0;
    for (int i = 0; i < n; ++i) {
        const char* id = get(list[i]).id;
        int len = 0;
        while (id[len]) ++len;
        if (k + len + 2 > cap) break;
        if (k) out[k++] = ',';
        for (int j = 0; j < len; ++j) out[k++] = id[j];
    }
    out[k] = 0;
}
}
