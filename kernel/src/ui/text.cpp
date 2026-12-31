#include "../ui/locale.hpp"
// ЫвакОС - шрифты интерфейса: разбор YKF2, измерение строк, кернинг.

#include "text.hpp"
#include "emoji.hpp"
#include "unifont.hpp"
#include "vecface.hpp"
#include "../lib/lock.hpp"
#include "../lib/new.hpp"

#include "packed.hpp"
extern "C" const yvak::u8 yvak_uifont_start[];
extern "C" const yvak::u8 yvak_uifont_end[];

namespace yvak::ui {
namespace {
struct __attribute__((packed)) FaceHdr {
    u8 family, reserved;
    u16 weight, size, ascent, descent, line;
    u32 glyphCount, glyphOff, bitmapOff;
    u16 kernTable, upem;
    u32 reserved2;
};
struct __attribute__((packed)) GlyphRec {
    u32 cp;
    i16 bx, by;
    u16 w, h, adv, pad;
    u32 bmpOff;
};
struct __attribute__((packed)) KernRec { u16 left, right; i16 value; u16 pad; };
struct __attribute__((packed)) KernHdr { u32 count, off; };

static_assert(sizeof(FaceHdr) == 32, "FaceHdr");
static_assert(sizeof(GlyphRec) == 20, "GlyphRec");

constexpr int MAX_FACES = 160;
constexpr u32 DIRECT = 0x500;
}

struct Face {
    const FaceHdr* h;
    const GlyphRec* glyphs;
    const u8* bitmaps;
    const KernRec* kern;
    u32 kernCount;
    u16* direct;
    int spaceAdv;
    // Векторное начертание: буквы рисует vecface.cpp, spare - чем рисовать то, чего в нём нет.
    VecFace* vec = nullptr;
    const Face* spare = nullptr;
    Face* next = nullptr;
};

namespace {
Face g_faces[MAX_FACES];
int g_nfaces = 0;
Face* volatile g_vecFaces = nullptr;
Lock g_vecLock;
bool g_ready = false;

const GlyphRec* findGlyph(const Face* f, u32 cp) {
    if (cp < DIRECT && f->direct) {
        u16 i = f->direct[cp];
        return i ? &f->glyphs[i - 1] : nullptr;
    }
    int lo = 0, hi = (int)f->h->glyphCount - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        u32 c = f->glyphs[mid].cp;
        if (c == cp) return &f->glyphs[mid];
        if (c < cp) lo = mid + 1; else hi = mid - 1;
    }
    return nullptr;
}

// Типографские знаки, которые проще показать своей заменой из основного шрифта, чем
// брать из запасного: тире, кавычки и пробелы должны быть в одном стиле с текстом.
bool hasStandIn(u32 cp) {
    switch (cp) {
        case 0x2212: case 0x2013: case 0x2014: case 0x2018: case 0x2019: case 0x201C: case 0x201D:
        case 0x201E: case 0xAB: case 0xBB: case 0xA0: case 0x2009: case 0x202F: case '\t': return true;
        default: return cp < 0x20;
    }
}

const GlyphRec* findOrFallback(const Face* f, u32 cp) {
    const GlyphRec* g = findGlyph(f, cp);
    if (g) return g;
    switch (cp) {
        case 0x2212: g = findGlyph(f, '-'); break;
        case 0x2013: case 0x2014: g = findGlyph(f, '-'); break;
        case 0x2018: case 0x2019: g = findGlyph(f, '\''); break;
        case 0x201C: case 0x201D: case 0x201E: case 0xAB: case 0xBB: g = findGlyph(f, '"'); break;
        case 0xA0: case 0x2009: case 0x202F: g = findGlyph(f, ' '); break;
        case '\t': g = findGlyph(f, ' '); break;
        default: break;
    }
    if (!g) g = findGlyph(f, '?');
    return g;
}
}

int utf8Decode(const char* s, int len, u32& cp) {
    const u8* p = (const u8*)s;
    u8 c = p[0];
    if (c < 0x80) { cp = c; return 1; }
    int n = (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
    if (n == 1 || (len >= 0 && n > len)) { cp = 0xFFFD; return 1; }
    u32 v = (n == 2) ? (c & 0x1F) : (n == 3) ? (c & 0x0F) : (c & 0x07);
    for (int i = 1; i < n; ++i) {
        if ((p[i] & 0xC0) != 0x80) { cp = 0xFFFD; return 1; }
        v = (v << 6) | (p[i] & 0x3F);
    }
    cp = v;
    return n;
}

int utf8Encode(u32 cp, char* out) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) { out[0] = (char)(0xC0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12)); out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F)); return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18)); out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

int utf8Prev(const char* s, int off) {
    if (off <= 0) return 0;
    --off;
    while (off > 0 && ((u8)s[off] & 0xC0) == 0x80) --off;
    return off;
}

int utf8Next(const char* s, int len, int off) {
    if (off >= len) return len;
    u32 cp;
    int n = utf8Decode(s + off, len - off, cp);
    return off + n > len ? len : off + n;
}

bool fontsInit() {
    if (g_ready) return true;
    u64 size = 0;
    const u8* d = unpackAsset(yvak_uifont_start, yvak_uifont_end, size);
    if (!d || size < 12 || d[0] != 'Y' || d[1] != 'K' || d[2] != 'F' || d[3] != '2') return false;
    u32 nf = *(const u32*)(d + 4);
    u32 nk = *(const u32*)(d + 8);
    const FaceHdr* fh = (const FaceHdr*)(d + 12);
    const KernHdr* kh = (const KernHdr*)(d + 12 + 32 * nf);
    if (nf > MAX_FACES) nf = MAX_FACES;
    for (u32 i = 0; i < nf; ++i) {
        Face& f = g_faces[i];
        f.h = &fh[i];
        f.glyphs = (const GlyphRec*)(d + fh[i].glyphOff);
        f.bitmaps = d + fh[i].bitmapOff;
        if (fh[i].kernTable < nk) {
            f.kern = (const KernRec*)(d + kh[fh[i].kernTable].off);
            f.kernCount = kh[fh[i].kernTable].count;
        } else { f.kern = nullptr; f.kernCount = 0; }
        f.direct = (u16*)allocBytes(DIRECT * sizeof(u16));
        if (f.direct) {
            for (u32 c = 0; c < DIRECT; ++c) f.direct[c] = 0;
            for (u32 g = 0; g < fh[i].glyphCount; ++g)
                if (f.glyphs[g].cp < DIRECT) f.direct[f.glyphs[g].cp] = (u16)(g + 1);
        }
        const GlyphRec* sp = findGlyph(&f, ' ');
        f.spaceAdv = sp ? sp->adv : fh[i].size * 16;
    }
    g_nfaces = (int)nf;
    g_ready = nf > 0;
    return g_ready;
}

namespace {
const Face* findVec(const VecFace* v) { for (const Face* f = g_vecFaces; f; f = f->next) if (f->vec == v) return f; return nullptr; }

const Face* vecFont(int size, int weight, int family) {
    VecFace* v = vecFace(size, weight, family);
    if (!v) return nullptr;
    if (const Face* f = findVec(v)) return f;
    Guard g(g_vecLock);
    if (const Face* f = findVec(v)) return f;
    Face* f = new Face();
    FaceHdr* h = new FaceHdr();
    if (!f || !h) { delete f; delete h; return nullptr; }
    VecMetrics m = vecMetrics(v);
    h->family = (u8)family; h->weight = (u16)weight; h->size = (u16)size;
    h->ascent = (u16)m.ascent; h->descent = (u16)m.descent; h->line = (u16)m.line; h->upem = 1000;
    f->h = h; f->glyphs = nullptr; f->bitmaps = nullptr; f->kern = nullptr; f->kernCount = 0; f->direct = nullptr;
    f->spaceAdv = m.spaceAdv; f->vec = v;
    f->spare = font(size, weight, vecFamilyMono(family) ? MONO : SANS);
    f->next = g_vecFaces;
    asm volatile("" ::: "memory");
    g_vecFaces = f;
    return f;
}
}

const Face* font(int size, int weight, int family) {
    if (!g_ready) return nullptr;
    if (family >= VEC_FAMILY) {
        if (const Face* f = vecFont(size, weight, family)) return f;
        family = SANS;
    }
    const Face* best = nullptr;
    int bestScore = 1 << 30;
    for (int i = 0; i < g_nfaces; ++i) {
        const FaceHdr* h = g_faces[i].h;
        if (h->family != family) continue;
        int ds = (int)h->size - size; if (ds < 0) ds = -ds;
        int dw = (int)h->weight - weight; if (dw < 0) dw = -dw;

        int score = ds * 1000 + dw;
        if (score < bestScore) { bestScore = score; best = &g_faces[i]; }
    }
    if (!best) best = &g_faces[0];
    return best;
}

// Двойники считаются один раз: текст на экране рисуется тысячи раз в кадре, а
// перебирать все кегли на каждую строку незачем.
const Face* scaledFace(const Face* f, int k) {
    if (!f || k == 1) return f;
    if (f->vec) return font(f->h->size * k, f->h->weight, f->h->family);
    static const Face* doubled[MAX_FACES];
    static bool known[MAX_FACES];
    int index = (int)(f - g_faces);
    if (k == 2 && known[index]) return doubled[index];
    const Face* found = nullptr;
    int want = (int)f->h->size * k;
    for (int i = 0; i < g_nfaces && !found; ++i) {
        const FaceHdr* h = g_faces[i].h;
        if (h->family == f->h->family && h->weight == f->h->weight && h->size == want) found = &g_faces[i];
    }
    if (k == 2) { doubled[index] = found; known[index] = true; }
    return found;
}

int faceSize(const Face* f)   { return f ? f->h->size : 14; }
int ascent(const Face* f)     { return f ? f->h->ascent : 12; }
int descent(const Face* f)    { return f ? f->h->descent : 4; }
int lineHeight(const Face* f) { return f ? f->h->line : 18; }

int kern64(const Face* f, u32 left, u32 right) {
    if (!f || !f->kernCount || left > 0xFFFF || right > 0xFFFF) return 0;
    u32 key = (left << 16) | right;
    int lo = 0, hi = (int)f->kernCount - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        u32 k = ((u32)f->kern[mid].left << 16) | f->kern[mid].right;
        if (k == key) return (int)f->kern[mid].value * (int)f->h->size * 64 / (int)f->h->upem;
        if (k < key) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}

int advance64(const Face* f, u32 cp) {
    if (!f) return 8 * 64;
    if (cp == '\t') return f->spaceAdv * 4;
    if (f->vec) { Glyph g{}; return vecGlyph(f->vec, cp, g) ? g.adv64 : advance64(f->spare, cp); }
    int ua;
    if (!findGlyph(f, cp) && !hasStandIn(cp) && unifont::advance64(f->h->size, cp, ua)) return ua;
    const GlyphRec* g = findOrFallback(f, cp);
    return g ? g->adv : f->spaceAdv;
}

bool glyph(const Face* f, u32 cp, Glyph& out) {
    if (!f) return false;
    if (f->vec) {
        if (!vecGlyph(f->vec, cp, out)) return glyph(f->spare, cp, out);
        if (cp == '\t') out.adv64 = f->spaceAdv * 4;
        return true;
    }
    if (!findGlyph(f, cp) && !hasStandIn(cp) && unifont::glyph(f->h->size, cp, out)) return true;
    const GlyphRec* g = findOrFallback(f, cp);
    if (!g) return false;
    out.bmp = (g->w && g->h) ? f->bitmaps + g->bmpOff : nullptr;
    out.w = g->w; out.h = g->h; out.bx = g->bx; out.by = g->by;
    out.adv64 = (cp == '\t') ? f->spaceAdv * 4 : g->adv;
    return true;
}

int textWidth(const Face* f, const char* s, int len) {
    if (len < 0) s = locale::tr(s);
    if (!s) return 0;
    if (len < 0) { len = 0; while (s[len]) ++len; }
    int pen = 0; u32 prev = 0;
    for (int i = 0; i < len;) {
        int ei, en = emojiMatch(s + i, len - i, ei);
        if (en) { if (ei >= 0) pen += emojiAdvance64(faceSize(f)); i += en; prev = 0; continue; }
        u32 cp; i += utf8Decode(s + i, len - i, cp);
        if (cp == '\n') break;
        if (prev) pen += kern64(f, prev, cp);
        pen += advance64(f, cp);
        prev = cp;
    }
    return (pen + 32) >> 6;
}

int fitBytes(const Face* f, const char* s, int len, int maxW) {
    if (len < 0) { len = 0; while (s[len]) ++len; }
    int pen = 0; u32 prev = 0;
    int lim = maxW << 6;
    for (int i = 0; i < len;) {
        int ei, en = emojiMatch(s + i, len - i, ei);
        if (en) {
            int a = ei >= 0 ? emojiAdvance64(faceSize(f)) : 0;
            if (pen + a > lim) return i;
            pen += a; prev = 0; i += en;
            continue;
        }
        u32 cp; int n = utf8Decode(s + i, len - i, cp);
        int a = advance64(f, cp) + (prev ? kern64(f, prev, cp) : 0);
        if (pen + a > lim) return i;
        pen += a; prev = cp; i += n;
    }
    return len;
}

int hitTest(const Face* f, const char* s, int len, int x) {
    if (len < 0) { len = 0; while (s[len]) ++len; }
    int pen = 0; u32 prev = 0;
    int target = x << 6;
    for (int i = 0; i < len;) {
        int ei, en = emojiMatch(s + i, len - i, ei);
        if (en) {
            int a = ei >= 0 ? emojiAdvance64(faceSize(f)) : 0;
            if (target < pen + a / 2) return i;
            pen += a; prev = 0; i += en;
            continue;
        }
        u32 cp; int n = utf8Decode(s + i, len - i, cp);
        if (cp == '\n') return i;
        int a = advance64(f, cp) + (prev ? kern64(f, prev, cp) : 0);
        if (target < pen + a / 2) return i;
        pen += a; prev = cp; i += n;
    }
    return len;
}

int caretX(const Face* f, const char* s, int len, int off) {
    if (off > len) off = len;
    return textWidth(f, s, off);
}
}
