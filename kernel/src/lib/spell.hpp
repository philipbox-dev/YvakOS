// ЫвакОС - орфография: ход по сжатому автомату словоформ (его собирает tools/genspell.py) и
// подсказки. Без зависимостей от ядра (tests/test_spell.cpp).
#pragma once
#include "../types.h"

namespace yvak::spell {
constexpr int WORD_MAX = 40, TIPS = 5;

inline u32 lower(u32 c) {
    if ((c >= 'A' && c <= 'Z') || (c >= 0x410 && c <= 0x42F)) return c + 32;
    return c == 0x401 ? 0x451 : c;
}
inline bool isLower(u32 c) { return (c >= 'a' && c <= 'z') || (c >= 0x430 && c <= 0x44F) || c == 0x451; }
inline bool cyr(u32 c) { return (c >= 0x410 && c <= 0x44F) || c == 0x401 || c == 0x451; }
inline bool lat(u32 c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
inline bool letter(u32 c) { return cyr(c) || lat(c); }
inline bool joint(u32 c) { return c == '-' || c == '\'' || c == 0x2019; }

struct Word {
    u32 c[WORD_MAX + 1] = {};
    int n = 0;
    bool same(const Word& o) const { if (n != o.n) return false; for (int i = 0; i < n; ++i) if (c[i] != o.c[i]) return false; return true; }
};

class Dict {
public:
    bool load(const u8* data, u64 size) {
        if (!data || size < HEAD || data[0] != 'Y' || data[1] != 'S' || data[2] != 'P' || data[3] != 'L') return false;
        const u32* h = reinterpret_cast<const u32*>(data);
        if (h[1] > 48 || size < HEAD + (u64)h[2] * 4 || h[2] < 2) return false;
        nabc_ = (int)h[1]; count_ = h[2];
        abc_ = reinterpret_cast<const u16*>(data + 16);
        edges_ = reinterpret_cast<const u32*>(data + HEAD);
        return true;
    }
    bool ready() const { return edges_; }
    int index(u32 c) const {
        if (c == 0x451) c = 0x435;                          // ё и е не различаю
        if (c == 0x2019) c = '\'';
        for (int i = 0; i < nabc_; ++i) if (abc_[i] == c) return i;
        return -1;
    }
    // Слово строчными буквами.
    bool has(const u32* w, int n) const {
        u32 node = 1;
        for (int i = 0; i < n; ++i) {
            int k = index(w[i]);
            u32 e = k < 0 || !node ? 0 : edge(node, k);
            if (!e) return false;
            if (i == n - 1) return e & END;
            node = e >> 8;
        }
        return false;
    }

    // Ближайшие слова: не дальше двух правок, перестановка соседних букв считается одной.
    int near(const Word& w, Word* out, int max) const {
        Search s{ *this, w, out, max };
        if (w.n < 2 || w.n > WORD_MAX - 3) return 0;
        for (int i = 0; i < w.n; ++i) {
            s.w[i] = index(w.c[i]);
            for (int k = 0; k < nabc_; ++k) s.swap[i][k] = (u8)(k == s.w[i] ? 0 : alike(w.c[i], abc_[k]) ? STEP - 2 : STEP);
        }
        for (int i = 0; i <= w.n; ++i) s.row[0][i] = i * STEP;
        s.limit = (w.n < 4 ? 1 : 2) * STEP + STEP - 1;
        s.go(1, 1);
        // В длинном слове ошибок бывает и три, но ищем так далеко, только если ближе ничего нет.
        if (!s.found && w.n >= 9) { s.limit += STEP; s.go(1, 1); }
        return s.found;
    }

private:
    static constexpr u64 HEAD = 16 + 96;
    static constexpr u32 LAST = 1 << 6, END = 1 << 7;
    static constexpr int STEP = 4;                          // цена правки; мелочь сверху решает порядок
    const u32* edges_ = nullptr;
    const u16* abc_ = nullptr;
    u32 count_ = 0;
    int nabc_ = 0;

    // Буквы, которые путают на слух: такая замена дешевле.
    static bool alike(u32 a, u32 b) {
        static constexpr char16_t PAIRS[] = u"аоеиеяиыеэшщсзтдпбфвкгшжийцсьъуюaeeiiosckyieou";
        for (int i = 0; PAIRS[i] && PAIRS[i + 1]; i += 2) {
            if ((PAIRS[i] == a && PAIRS[i + 1] == b) || (PAIRS[i] == b && PAIRS[i + 1] == a)) return true;
        }
        return false;
    }

    u32 edge(u32 node, int k) const {
        for (u32 i = node; i < count_; ++i) {
            if ((int)(edges_[i] & 63) == k) return edges_[i];
            if (edges_[i] & LAST) break;
        }
        return 0;
    }

    struct Search {
        const Dict& d;
        const Word& src;
        Word* out;
        int max, found = 0, limit = 0;
        int w[WORD_MAX] = {}, path[WORD_MAX + 4] = {}, cost[16] = {};
        u8 swap[WORD_MAX][48] = {};
        int row[WORD_MAX + 4][WORD_MAX + 1] = {};

        static int min(int a, int b) { return a < b ? a : b; }
        void keep(int depth, int c) {
            // Первую букву путают редко: такие подсказки ниже.
            if (path[1] != w[0]) c += 2;
            if (depth != src.n) c += 1;
            if (c > limit || (found == max && c >= cost[found - 1])) return;
            int at = found < max ? found++ : max - 1;
            while (at > 0 && cost[at - 1] > c) { out[at] = out[at - 1]; cost[at] = cost[at - 1]; --at; }
            Word& o = out[at];
            o.n = depth;
            for (int i = 0; i < depth; ++i) o.c[i] = d.abc_[path[i + 1]];
            cost[at] = c;
            if (found == max) limit = min(limit, cost[max - 1]);
        }
        void go(u32 node, int depth) {
            if (depth > src.n + 3) return;
            for (u32 i = node; i < d.count_; ++i) {
                u32 e = d.edges_[i];
                int k = (int)(e & 63);
                path[depth] = k;
                int* r = row[depth];
                const int* up = row[depth - 1];
                int least = r[0] = depth * STEP;
                for (int j = 1; j <= src.n; ++j) {
                    int v = min(min(up[j], r[j - 1]) + STEP, up[j - 1] + swap[j - 1][k]);
                    if (depth > 1 && j > 1 && k == w[j - 2] && path[depth - 1] == w[j - 1]) v = min(v, row[depth - 2][j - 2] + STEP - 2);
                    r[j] = v;
                    least = min(least, v);
                }
                if (least <= limit) {
                    if (e & END) keep(depth, r[src.n]);
                    if (e >> 8) go(e >> 8, depth + 1);
                }
                if (e & LAST) break;
            }
        }
    };
};

// Слово, набранное не в той раскладке: "ghbdtn" вместо "привет" и наоборот.
inline Word otherLayout(const Word& w) {
    static constexpr char16_t LAT[] = u"qwertyuiop[]asdfghjkl;'zxcvbnm,.`", CYR[] = u"йцукенгшщзхъфывапролджэячсмитьбюё";
    Word o;
    for (int i = 0; i < w.n; ++i) {
        u32 r = 0;
        for (int k = 0; LAT[k]; ++k) {
            if (w.c[i] == LAT[k]) r = CYR[k];
            else if (w.c[i] == CYR[k]) r = LAT[k];
        }
        if (!r) return Word();
        o.c[o.n++] = r;
    }
    return o;
}

inline int decode(const char* s, int n, u32& cp) {
    u8 a = (u8)s[0];
    if (a < 0x80) { cp = a; return 1; }
    int k = a >= 0xF0 ? 4 : a >= 0xE0 ? 3 : a >= 0xC0 ? 2 : 0;
    if (!k || k > n) { cp = 0xFFFD; return 1; }
    cp = a & (0x3F >> (k - 1));
    for (int i = 1; i < k; ++i) cp = cp << 6 | ((u8)s[i] & 0x3F);
    return k;
}

// Следующее слово, которое стоит проверять: from..to в байтах. Адреса, пути, имена с цифрами,
// сокращения прописными и одиночные буквы пропускаются.
inline bool nextWord(const char* s, int len, int& at, int& from, int& to, Word& w) {
    while (at < len) {
        while (at < len && (u8)s[at] <= ' ') ++at;
        int end = at;
        while (end < len && (u8)s[end] > ' ') ++end;
        // Кусок без пробелов: ссылка или имя файла целиком не наше дело.
        bool skip = false;
        for (int i = at; i < end && !skip; ++i) {
            char c = s[i];
            if (c == '/' || c == '\\' || c == '@' || c == '_' || c == '#' || c == '$' || c == '<' || c == '>') skip = true;
            if (c == '.' && i + 1 < end && i > at && (((u8)s[i + 1] >= 'a' && (u8)s[i + 1] <= 'z') || (s[i + 1] >= '0' && s[i + 1] <= '9'))) skip = true;
        }
        if (skip) { at = end; continue; }
        while (at < end) {
            u32 cp;
            int k = decode(s + at, end - at, cp);
            if (!letter(cp) && !(cp >= '0' && cp <= '9')) { at += k; continue; }
            from = at;
            w.n = 0;
            int caps = 0, all = 0;
            bool digit = false, alien = false, c1 = false, l1 = false;
            to = at;
            while (at < end) {
                k = decode(s + at, end - at, cp);
                bool d = cp >= '0' && cp <= '9';
                if (!letter(cp) && !d && !joint(cp)) {
                    if (cp >= 0x80 && cp != 0xAB && cp != 0xBB && !(cp >= 0x2010 && cp <= 0x2044)) alien = true; else break;
                }
                digit |= d; c1 |= cyr(cp); l1 |= lat(cp);
                if (letter(cp)) { ++all; if (!isLower(cp)) ++caps; }
                if (w.n < WORD_MAX) w.c[w.n] = cp;
                ++w.n;
                at += k;
                if (!joint(cp)) to = at;
            }
            int n = 0, last = 0;                            // хвостовые дефисы и кавычки не часть слова
            for (int i = 0; i < w.n && i < WORD_MAX; ++i) { ++n; if (!joint(w.c[i])) last = n; }
            bool tooLong = w.n > WORD_MAX;
            w.n = last;
            if (digit || alien || tooLong || all < 2 || (c1 && l1) || caps == all || (caps > 1 && l1)) continue;
            return true;
        }
    }
    return false;
}

struct Dicts {
    Dict ru, en;
    // Ещё одна проверка: слова, которые добавил человек.
    bool (*own)(const Word& lower) = nullptr;

    bool whole(const Word& w) const { return cyr(w.c[0]) ? ru.has(w.c, w.n) : en.has(w.c, w.n); }
    bool good(const Word& word) const {
        Word w = word;
        for (int i = 0; i < w.n; ++i) w.c[i] = lower(w.c[i]);
        if (!(cyr(w.c[0]) ? ru : en).ready() || whole(w) || (own && own(w))) return true;
        // "чёрно-белый", "дай-ка": по частям.
        bool parted = false;
        for (int i = 0, a = 0; i <= w.n; ++i) {
            if (i < w.n && w.c[i] != '-') continue;
            if (i == w.n && !parted) return false;
            Word p;
            for (int k = a; k < i; ++k) p.c[p.n++] = w.c[k];
            if (!p.n || (!whole(p) && !(own && own(p)))) return false;
            parted = true;
            a = i + 1;
        }
        return true;
    }
    int tips(const Word& word, Word* out, int max) const {
        Word w = word;
        int caps = 0;
        for (int i = 0; i < w.n; ++i) { u32 l = lower(w.c[i]); caps += l != w.c[i]; w.c[i] = l; }
        int n = 0;
        Word o = otherLayout(w);
        if (o.n && good(o) && max) out[n++] = o;
        n += (cyr(w.c[0]) ? ru : en).near(w, out + n, max - n);
        if (caps && lower(word.c[0]) != word.c[0])          // большая буква как была
            for (int i = 0; i < n; ++i) {
                u32& c = out[i].c[0];
                if (c == 0x451) c = 0x401; else if (isLower(c)) c -= 32;
            }
        return n;
    }
};
}
