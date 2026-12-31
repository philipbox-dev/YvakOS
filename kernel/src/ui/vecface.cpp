// ЫвакОС - векторные шрифты в интерфейсе (см. vecface.hpp).
#include "vecface.hpp"
#include "vecoutlines.hpp"
#include "image.hpp"
#include "../font/vecfont.hpp"
#include "../lib/klog.hpp"
#include "../lib/lock.hpp"
#include "../lib/new.hpp"
#include "../lib/string.h"

extern "C" const yvak::u8 yvak_fonts_start[];
extern "C" const yvak::u8 yvak_fonts_end[];

namespace yvak::ui {
namespace {
struct __attribute__((packed)) PackRow { char name[40]; u16 weight, flags; u32 off, size, zsize, family, zero; };
static_assert(sizeof(PackRow) == 64, "PackRow");
constexpr u16 F_ITALIC = 1, F_MONO = 2;
constexpr int MAX_FILES = 192;
constexpr u32 DIRECT = 0x500, HASH = 256;
constexpr u64 MAX_FONT = 32u << 20;

struct Cut {                                     // один файл: семейство в одном весе
    int family = 0, weight = 400;
    bool italic = false, broken = false;
    const PackRow* row = nullptr;                // из образа, распаковывается по первой просьбе
    u8* data = nullptr;
    font::VecFont* f = nullptr;
};
struct Family { char name[64]; bool mono, own; };

Lock g_lock;                                     // списки и разбор шрифтов
Family g_fam[MAX_VEC_FAMILIES];
Cut g_cut[MAX_FILES];
volatile int g_nfam = 0;
int g_ncut = 0;
bool g_scanned = false;

struct Drawn { u32 cp; Glyph g; bool has; Drawn* next; };
}

struct VecFace {
    int family = 0, size = 0, asked = 0;
    const Cut* cut = nullptr;
    Lock lock;                                   // рисование букв, у каждого начертания свой
    font::Raster raster;
    font::Outline out;
    Drawn* volatile direct[DIRECT] = {};
    Drawn* volatile hash[HASH] = {};
    VecFace* next = nullptr;
};

namespace {
VecFace* volatile g_faces = nullptr;

void scan() {
    if (g_scanned) return;
    g_scanned = true;
    const u8* d = yvak_fonts_start; u64 n = (u64)(yvak_fonts_end - yvak_fonts_start);
    if (n < 8 || memcmp(d, "YPF1", 4)) return;
    u32 rows = *(const u32*)(d + 4);
    if (rows > MAX_FILES || 8 + (u64)rows * sizeof(PackRow) > n) return;
    const PackRow* r = (const PackRow*)(d + 8);
    int top = 0;
    for (u32 i = 0; i < rows; ++i) {
        if (r[i].family >= (u32)MAX_VEC_FAMILIES || (u64)r[i].off + r[i].zsize > n) continue;
        Family& f = g_fam[r[i].family];
        memcpy(f.name, r[i].name, 40); f.name[39] = 0;
        f.mono = r[i].flags & F_MONO; f.own = false;
        Cut& c = g_cut[g_ncut++];
        c.family = (int)r[i].family; c.weight = r[i].weight; c.italic = r[i].flags & F_ITALIC; c.row = &r[i];
        if (c.family + 1 > top) top = c.family + 1;
    }
    g_nfam = top;
}

bool load(Cut& c) {
    if (c.f) return true;
    if (c.broken) return false;
    c.broken = true;
    if (!c.data && c.row) {
        c.data = (u8*)allocBytes(c.row->size);
        u64 got = 0;
        if (!c.data || !inflateRaw(yvak_fonts_start + c.row->off, c.row->zsize, c.data, c.row->size, got) || got != c.row->size) {
            klog::f("шрифты: %s не распаковался\n", c.row->name);
            freeBytes(c.data); c.data = nullptr;
            return false;
        }
    }
    font::VecFont* f = new font::VecFont();
    if (!f || !f->open(c.data, c.row ? c.row->size : MAX_FONT)) { delete f; return false; }
    c.f = f; c.broken = false;
    return true;
}

void putName(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
int absi(int v) { return v < 0 ? -v : v; }

Cut* pick(int family, int weight, bool italic) {
    Cut* best = nullptr; int score = 1 << 30;
    for (int k = 0; k < g_ncut; ++k) {
        Cut& c = g_cut[k];
        if (c.family != family || c.broken) continue;
        int s = absi(c.weight - weight) + (c.italic != italic ? 2000 : 0);
        if (s < score) { score = s; best = &c; }
    }
    return best;
}

Drawn* drawGlyph(VecFace* v, u32 cp) {
    Drawn* d = new Drawn();
    if (!d) return nullptr;
    d->cp = cp;
    const font::VecFont& f = *v->cut->f;
    int id = f.glyphFor(cp);
    d->has = id != 0;
    if (!id) return d;
    float s = (float)v->size / (float)f.unitsPerEm();
    int adv = (int)((float)f.advance(id) * s * 64 + 0.5f);
    // У моноширинного клетка целая, иначе столбцы в Терминале разъедутся.
    d->g.adv64 = g_fam[v->family - VEC_FAMILY].mono ? (adv + 32) & ~63 : adv;
    const float m[6] = { s, 0, 0, -s, 0, 0 };
    font::Mask k;
    if (f.outline(id, v->out) && v->raster.draw(v->out, m, k, MAX_VEC_SIZE * 4) && k.w > 0) {
        d->g.w = k.w; d->g.h = k.h; d->g.bx = k.x; d->g.by = -k.y; d->g.bmp = k.px.take();
    }
    return d;
}
}

int vecFamilies() { if (!g_scanned) { Guard g(g_lock); scan(); } return g_nfam; }
const char* vecFamilyName(int family) { int i = family - VEC_FAMILY; return i >= 0 && i < vecFamilies() ? g_fam[i].name : ""; }
bool vecFamilyMono(int family) { int i = family - VEC_FAMILY; return i >= 0 && i < vecFamilies() && g_fam[i].mono; }
bool vecFamilyOwn(int family) { int i = family - VEC_FAMILY; return i >= 0 && i < vecFamilies() && g_fam[i].own; }
int vecFamilyByName(const char* name) {
    for (int i = 0, n = vecFamilies(); i < n; ++i) if (g_fam[i].name[0] && !strcmp(g_fam[i].name, name)) return VEC_FAMILY + i;
    return -1;
}

int vecAddFont(const u8* data, u64 n, const char** why) {
    *why = "";
    font::VecFont* f = new font::VecFont();
    u8* copy = n && n <= MAX_FONT ? (u8*)allocBytes(n) : nullptr;
    if (!f || !copy) { delete f; freeBytes(copy); *why = "Файл слишком большой."; return -1; }
    memcpy(copy, data, n);
    if (!f->open(copy, n) || !f->glyphFor('A')) { delete f; freeBytes(copy); *why = "Это не шрифт TTF или OTF, или он повреждён."; return -1; }
    char name[64];
    if (!f->nameOf(16, name, sizeof(name)) && !f->nameOf(1, name, sizeof(name))) putName(name, "Без имени", sizeof(name));
    vecFamilies();
    Guard g(g_lock);
    int fam = -1;
    for (int i = 0; i < g_nfam; ++i) if (!strcmp(g_fam[i].name, name)) fam = i;
    if (fam >= 0 && !g_fam[fam].own) { delete f; freeBytes(copy); *why = "Такой шрифт уже есть в системе."; return -1; }
    // Тот же файл второй раз: старое начертание остаётся, его могли запомнить окна.
    for (int i = 0; fam >= 0 && i < g_ncut; ++i)
        if (g_cut[i].family == fam && g_cut[i].weight == f->weight() && g_cut[i].italic == f->italic()) { delete f; freeBytes(copy); return VEC_FAMILY + fam; }
    if (g_ncut >= MAX_FILES || (fam < 0 && g_nfam >= MAX_VEC_FAMILIES)) { delete f; freeBytes(copy); *why = "Слишком много шрифтов."; return -1; }
    if (fam < 0) {
        fam = g_nfam;
        putName(g_fam[fam].name, name, sizeof(g_fam[fam].name));
        g_fam[fam].mono = f->mono(); g_fam[fam].own = true;
        g_nfam = fam + 1;
    }
    Cut& c = g_cut[g_ncut];
    c.family = fam; c.weight = f->weight(); c.italic = f->italic(); c.data = copy; c.f = f;
    ++g_ncut;
    return VEC_FAMILY + fam;
}

const font::VecFont* vecOutlines(int family, int weight, bool italic) {
    int i = family - VEC_FAMILY;
    if (i < 0 || i >= vecFamilies()) return nullptr;
    Guard g(g_lock);
    Cut* c = pick(i, weight, italic);
    return c && load(*c) ? c->f : nullptr;
}

VecFace* vecFace(int size, int weight, int family) {
    int i = family - VEC_FAMILY;
    if (i < 0 || i >= vecFamilies()) return nullptr;
    size = size < 4 ? 4 : size > MAX_VEC_SIZE ? MAX_VEC_SIZE : size;
    // Начертания не удаляются, поэтому список читается без замка.
    for (VecFace* v = g_faces; v; v = v->next) if (v->family == family && v->size == size && v->asked == weight) return v;
    Guard g(g_lock);
    for (VecFace* v = g_faces; v; v = v->next) if (v->family == family && v->size == size && v->asked == weight) return v;
    Cut* best = pick(i, weight, false);
    if (!best || !load(*best)) return nullptr;
    VecFace* v = new VecFace();
    if (!v) return nullptr;
    v->family = family; v->size = size; v->asked = weight; v->cut = best;
    v->next = g_faces;
    asm volatile("" ::: "memory");
    g_faces = v;
    return v;
}

VecMetrics vecMetrics(const VecFace* v) {
    const font::VecFont& f = *v->cut->f;
    int e = f.unitsPerEm(), a = (f.ascent() * v->size + e / 2) / e, d = (f.descent() * v->size + e / 2) / e;
    // Бывают шрифты с нелепыми полями сверху и снизу: строка не должна раздуваться вдвое.
    if (a < v->size / 2 || a > v->size * 3 / 2) a = v->size * 9 / 10;
    if (d < 0 || d > v->size * 2 / 3) d = v->size / 4;
    int sp = f.glyphFor(' ');
    return { a, d, a + d + v->size / 8, sp ? f.advance(sp) * v->size * 64 / e : v->size * 16, v->cut->weight };
}

bool vecGlyph(VecFace* v, u32 cp, Glyph& out) {
    Drawn* d = cp < DIRECT ? v->direct[cp] : v->hash[cp % HASH];
    if (cp >= DIRECT) while (d && d->cp != cp) d = d->next;
    if (!d) {
        Guard g(v->lock);
        d = cp < DIRECT ? v->direct[cp] : v->hash[cp % HASH];
        if (cp >= DIRECT) while (d && d->cp != cp) d = d->next;
        if (!d) {
            d = drawGlyph(v, cp);
            if (!d) return false;
            asm volatile("" ::: "memory");
            if (cp < DIRECT) v->direct[cp] = d;
            else { d->next = v->hash[cp % HASH]; asm volatile("" ::: "memory"); v->hash[cp % HASH] = d; }
        }
    }
    if (d->has) out = d->g;
    return d->has;
}
}
