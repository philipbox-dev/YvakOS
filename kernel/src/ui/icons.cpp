// ЫвакОС - разбор YKI2 и поиск картинок по имени.
#include "icons.hpp"

#include "packed.hpp"
#include "icon_filter.hpp"
#include "image.hpp"
#include "../lib/lock.hpp"
extern "C" const yvak::u8 yvak_uiicons_start[];
extern "C" const yvak::u8 yvak_uiicons_end[];

namespace yvak::ui::icons {
namespace {
struct __attribute__((packed)) Rec {
    char name[32];
    u16 size;
    u8 kind, pad;
    i16 hotX, hotY;
    u32 off, pad2;
};
static_assert(sizeof(Rec) == 48, "Rec");

constexpr int MAX = 4096;
constexpr int HASH = 512;

Image g_img[MAX];
const char* g_name[MAX];
int g_next[MAX];
int g_head[HASH];
int g_chain[MAX];
int g_n = 0;
bool g_breeze = false;

// Отфильтрованные копии плиток приложений: делаются при первом показе и живут, пока
// фильтр тот же. Рисуют из разных потоков (окна браузера), поэтому под замком.
int g_filter = iconfilter::NONE;
u32 g_dark = 0, g_light = 0;
Image g_filt[MAX];
bool g_filtDone[MAX];
Lock g_filtLock;

const Image* filtered(int k) {
    if (g_filter == iconfilter::NONE || g_img[k].kind != 1) return &g_img[k];
    Guard gd(g_filtLock);
    if (g_filtDone[k]) return g_filt[k].data ? &g_filt[k] : &g_img[k];
    g_filtDone[k] = true;
    int w = g_img[k].w, h = g_img[k].h;
    u32* px = static_cast<u32*>(allocBytes((u64)w * h * 4));
    if (!px) return &g_img[k];
    iconfilter::apply(g_filter, (const u32*)g_img[k].data, px, w, h, g_dark, g_light);
    g_filt[k] = g_img[k];
    g_filt[k].data = (const u8*)px;
    return &g_filt[k];
}

bool isAppTile(const char* name) { return name[0] == 'a' && name[1] == 'p' && name[2] == 'p' && name[3] == '-'; }

u32 hashOf(const char* s) {
    u32 h = 2166136261u;
    for (; *s; ++s) { h ^= (u8)*s; h *= 16777619u; }
    return h & (HASH - 1);
}
bool eq(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}
int firstOf(const char* name) {
    for (int i = g_head[hashOf(name)]; i >= 0; i = g_chain[i])
        if (eq(g_name[i], name)) return i;
    return -1;
}
}

bool init() {
    for (int i = 0; i < HASH; ++i) g_head[i] = -1;
    u64 size = 0;
    const u8* d = unpackAsset(yvak_uiicons_start, yvak_uiicons_end, size);
    if (!d || size < 8 || d[0] != 'Y' || d[1] != 'K' || d[2] != 'I' || d[3] != '2') return false;
    u32 n = *(const u32*)(d + 4);
    const Rec* rec = (const Rec*)(d + 8);
    if (n > MAX) n = MAX;
    int last = -1;
    for (u32 i = 0; i < n; ++i) {
        Image& im = g_img[i];
        im.data = d + rec[i].off;
        im.w = im.h = rec[i].size;
        im.kind = rec[i].kind;
        im.hotX = rec[i].hotX; im.hotY = rec[i].hotY;
        g_name[i] = rec[i].name;
        g_next[i] = -1;
        g_chain[i] = -1;
        if (last >= 0 && eq(g_name[last], g_name[i])) {
            g_next[last] = (int)i;
        } else {
            u32 h = hashOf(g_name[i]);
            g_chain[i] = g_head[h];
            g_head[h] = (int)i;
        }
        last = (int)i;
    }
    g_n = (int)n;
    return true;
}

bool has(const char* name) { return firstOf(name) >= 0; }

bool addPicture(const char* name, const u8* data, u64 size) {
    static char names[64][32];
    static int used = 0;
    Surface pic;
    if (firstOf(name) >= 0) return true;
    if (!decodeImage(data, size, pic) || !pic.px) return false;
    Guard gd(g_filtLock);
    if (used >= 64 || g_n >= MAX || firstOf(name) >= 0) return false;
    char* keep = names[used++];
    int k = 0;
    for (; name[k] && k < 31; ++k) keep[k] = name[k];
    keep[k] = 0;
    // Строки подряд: рисование ждёт картинку без отступов.
    u32* px = static_cast<u32*>(allocBytes((u64)pic.w * pic.h * 4));
    if (!px) return false;
    for (int y = 0; y < pic.h; ++y) for (int x = 0; x < pic.w; ++x) px[y * pic.w + x] = pic.row(y)[x];
    int i = g_n;
    g_img[i] = Image{ (const u8*)px, pic.w, pic.h, 1, 0, 0 };
    pic.release();
    g_name[i] = keep;
    g_next[i] = -1;
    u32 h = hashOf(keep);
    g_chain[i] = g_head[h];
    __atomic_store_n(&g_n, i + 1, __ATOMIC_RELEASE);
    __atomic_store_n(&g_head[h], i, __ATOMIC_RELEASE);
    return true;
}

void setBreeze(bool on) { g_breeze = on; }

void setFilter(int kind, u32 dark, u32 light) {
    if (kind == g_filter && dark == g_dark && light == g_light) return;
    Guard gd(g_filtLock);
    for (int i = 0; i < g_n; ++i) {
        if (g_filt[i].data) freeBytes((void*)g_filt[i].data);
        g_filt[i].data = nullptr;
        g_filtDone[i] = false;
    }
    g_filter = kind; g_dark = dark; g_light = light;
}

const Image* find(const char* name, int size) {
    int i = -1;
    // В наборе Breeze есть не все плитки, остальные остаются родными.
    if (g_breeze && name[0] == 'a' && name[1] == 'p' && name[2] == 'p' && name[3] == '-') {
        char alt[34] = "b-";
        int k = 0;
        for (; name[k] && k < 31; ++k) alt[k + 2] = name[k];
        alt[k + 2] = 0;
        i = firstOf(alt);
    }
    if (i < 0) i = firstOf(name);
    if (i < 0) return nullptr;
    int best = i, bestUnder = -1, pick = -1;
    for (int k = i; k >= 0; k = g_next[k]) {
        if (g_img[k].w == size) { pick = k; break; }
        if (g_img[k].w < size) bestUnder = k;
        else { best = k; break; }
    }
    if (pick < 0) {
        if (g_img[i].kind == 0 && bestUnder >= 0) pick = bestUnder;
        else if (g_img[best].w >= size) pick = best;
        else pick = bestUnder >= 0 ? bestUnder : i;
    }
    return isAppTile(name) ? filtered(pick) : &g_img[pick];
}
}
