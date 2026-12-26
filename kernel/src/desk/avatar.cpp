// ЫвакОС - аватарки пользователя.

#include "../version.hpp"
#include "desk.hpp"
#include "../fs/paths.hpp"
#include "../apps/shell.hpp"
#include "../ui/image.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
const char* FACES[] = { "(^_^)", "(o_o)", "(>_<)", "(^o^)", "(-_-)", "[*_*]", "(=^.^=)", "(¬_¬)" };
constexpr int NFACES = sizeof(FACES) / sizeof(FACES[0]);

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

bool isFace(const char* av) { return av && (av[0] == '(' || av[0] == '[' || av[0] == '\\'); }

fs::Node* avatarDir() {
    fs::Node* d = fs::lookup(paths::FACES, nullptr);
    return d && d->isDir ? d : nullptr;
}

fs::Node* avatarNode(const char* av) {
    if (!av || !av[0] || isFace(av)) return nullptr;
    fs::Node* d = avatarDir();
    return d ? fs::find(d, av) : nullptr;
}

bool decodeNode(fs::Node* n, Surface& out) {
    if (n->data) return decodeImage((const u8*)n->data, n->size, out);
    u64 len = fs::sizeOf(n);
    if (!len || len > (32ull << 20)) return false;
    u8* buf = static_cast<u8*>(allocBytes(len));
    if (!buf) return false;
    bool ok = fs::readAt(n, 0, buf, len) == (i64)len && decodeImage(buf, len, out);
    freeBytes(buf);
    return ok;
}

struct Cached { fs::Node* node = nullptr; u64 size = 0; int d = 0; Surface s; bool bad = false; };
Cached g_cache[12];
int g_cacheNext = 0;

const Surface* picture(fs::Node* n, int d) {
    u64 sz = fs::sizeOf(n);
    for (Cached& c : g_cache)
        if (c.node == n && c.d == d && c.size == sz) return c.bad ? nullptr : &c.s;
    Cached& c = g_cache[g_cacheNext];
    g_cacheNext = (g_cacheNext + 1) % 12;
    c.s.release();
    c.node = n; c.size = sz; c.d = d; c.bad = true;
    Surface src;
    if (decodeNode(n, src) && c.s.alloc(d, d)) {
        scaleInto(src, c.s, true);
        c.bad = false;
    }
    src.release();
    return c.bad ? nullptr : &c.s;
}

bool isImgName(const char* s) {
    int n = (int)strlen(s);
    auto ends = [&](const char* e) {
        int m = (int)strlen(e);
        if (n < m) return false;
        for (int i = 0; i < m; ++i) {
            char a = s[n - m + i]; if (a >= 'A' && a <= 'Z') a += 32;
            if (a != e[i]) return false;
        }
        return true;
    };
    return ends(".png") || ends(".jpg") || ends(".jpeg") || ends(".qoi") || ends(".ykt") || ends(".bmp");
}
}

void drawAvatar(Painter& p, int cx, int cy, int r, const char* av, const char* name, bool shadow) {
    const Theme& t = theme();
    if (shadow) p.fillCircle((float)cx + r / 10 + 2, (float)cy + r / 10 + 2, (float)r, t.hardShadow);
    if (fs::Node* n = avatarNode(av)) {
        if (const Surface* s = picture(n, 2 * r)) {
            p.fillCircle((float)cx, (float)cy, (float)r, t.card);
            p.blitScaledRound(*s, Rect(cx - r, cy - r, 2 * r, 2 * r), (float)r);
            p.strokeCircle((float)cx, (float)cy, (float)r - 1.0f, r > 30 ? 3.0f : 2.0f, t.ink);
            return;
        }
    }
    p.fillCircle((float)cx, (float)cy, (float)r, t.accent);
    p.strokeCircle((float)cx, (float)cy, (float)r - 1.0f, r > 30 ? 3.0f : 2.0f, t.ink);
    Rect box(cx - r, cy - r, 2 * r, 2 * r);
    if (isFace(av)) {
        const char* face = av;
        char trimmed[32];
        int size = r * 2 / 3;
        if (r < 30) {
            int a = 0, b = (int)strlen(av);
            auto edge = [](char c) { return c == '(' || c == ')' || c == '[' || c == ']'; };
            while (a < b && edge(av[a])) ++a;
            while (b > a && edge(av[b - 1])) --b;
            int k = 0;
            for (int i = a; i < b && k < 31; ++i) trimmed[k++] = av[i];
            trimmed[k] = 0;
            if (k) face = trimmed;
        }
        const Face* f = font(size, BOLD, MONO);
        while (size > 9 && textWidth(f, face) > 2 * r - r / 3) f = font(size -= 2, BOLD, MONO);
        p.textIn(box, face, f, t.onAccent, AL_CENTER | AL_VCENTER);
        return;
    }
    char ini[8] = {0};
    u32 cp = 0;
    int nb = name && name[0] ? utf8Decode(name, -1, cp) : 0;
    if (cp >= 0x430 && cp <= 0x44F) cp -= 32;
    else if (cp == 0x451) cp = 0x401;
    else if (cp >= 'a' && cp <= 'z') cp -= 32;
    nb = nb ? utf8Encode(cp, ini) : 0;
    ini[nb] = 0;
    int fs = r * 4 / 5; if (fs > 40) fs = 40; if (fs < 12) fs = 12;
    p.textIn(box, ini, font(fs, 800), t.onAccent, AL_CENTER | AL_VCENTER);
}

void drawUserAvatar(Painter& p, int cx, int cy, int r, bool shadow) {
    drawAvatar(p, cx, cy, r, shell::userAvatar(), shell::userName(), shadow);
}

int avatarChoices(char (*out)[64], int max) {
    int n = 0;
    if (n < max) out[n++][0] = 0;
    int first = n;
    if (fs::Node* d = avatarDir()) {
        fs::list(d);
        for (fs::Node* c = d->firstChild; c && n < max; c = c->nextSibling)
            if (!c->isDir && isImgName(c->name) && strlen(c->name) < 64) {
                scopy(out[n++], c->name, 64);
            }
    }

    for (int i = first + 1; i < n; ++i)
        for (int j = i; j > first && strcmp(out[j - 1], out[j]) > 0; --j) {
            char t[64]; scopy(t, out[j], 64); scopy(out[j], out[j - 1], 64); scopy(out[j - 1], t, 64);
        }
    for (int i = 0; i < NFACES && n < max; ++i) { scopy(out[n++], FACES[i], 64); }
    return n;
}

bool hasLogo() { return fs::lookup("/usr/share/yvakos/logo.ykt", nullptr) != nullptr; }

bool drawLogo(Painter& p, Rect r) {
    static Surface cache[3];
    static int cacheSize[3] = {0, 0, 0};
    static bool missing = false;
    if (missing) return false;
    int d = r.w < r.h ? r.w : r.h;
    if (d <= 0) return false;
    int slot = -1;
    for (int i = 0; i < 3; ++i) if (cacheSize[i] == d) slot = i;
    if (slot < 0) {
        fs::Node* n = fs::lookup("/usr/share/yvakos/logo.ykt", nullptr);
        Surface src;
        if (!n || !decodeNode(n, src)) { missing = true; return false; }
        static int next = 0;
        slot = next; next = (next + 1) % 3;
        cache[slot].release();
        if (!cache[slot].alloc(d, d)) { src.release(); return false; }
        scaleInto(src, cache[slot], false);
        src.release();
        cacheSize[slot] = d;
    }
    p.blit(cache[slot], r.x + (r.w - d) / 2, r.y + (r.h - d) / 2);
    return true;
}

// Логотипы вписываем с полями по видимой части: у картинок щедрый прозрачный
// край, а у словесного ещё и пыль в альфе, поэтому порог, а не "не ноль".
int drawRelease(Painter& p, int x, int y, int size, Color face, Color side) {
    const Face* f = font(size, 800);
    int w = textWidth(f, YVAK_VERSION), depth = size / 14;
    Rect r(x, y, w + 4, size * 5 / 4);
    for (int i = depth; i > 0; --i) p.textIn(r.offset(i, i), YVAK_VERSION, f, side, AL_LEFT | AL_VCENTER);
    p.textIn(r, YVAK_VERSION, f, face, AL_LEFT | AL_VCENTER);
    return w + depth;
}

bool drawBrand(Painter& p, Rect r, Brand which) {
    static constexpr int ALPHA_FLOOR = 40;
    static const char* const FILES[2] = { "/usr/share/yvakos/yvakOS.ykt", "/usr/share/yvakos/yvakinc.ykt" };
    static Surface cache[2];
    Surface& c = cache[which];
    if (r.w <= 0 || r.h <= 0) return false;
    if (!c.px || (c.w != r.w && c.h != r.h)) {
        fs::Node* n = fs::lookup(FILES[which], nullptr);
        Surface src;
        if (!n || !decodeNode(n, src)) return false;
        int x0 = src.w, y0 = src.h, x1 = -1, y1 = -1;
        for (int y = 0; y < src.h; ++y) {
            const u32* row = src.row(y);
            for (int x = 0; x < src.w; ++x) {
                if ((int)(row[x] >> 24) <= ALPHA_FLOOR) continue;
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
            }
        }
        if (x1 < x0) { src.release(); return false; }
        Surface view;
        view.px = src.row(y0) + x0;
        view.w = x1 - x0 + 1; view.h = y1 - y0 + 1;
        view.stride = src.stride;
        view.owned = false;
        int w = r.w, h = view.h * r.w / view.w;
        if (h > r.h) { h = r.h; w = view.w * r.h / view.h; }
        c.release();
        bool ok = w > 0 && h > 0 && c.alloc(w, h);
        if (ok) scaleInto(view, c, false);
        src.release();
        if (!ok) return false;
    }
    p.blit(c, r.x + (r.w - c.w) / 2, r.y + (r.h - c.h) / 2);
    return true;
}

bool importAvatar(const char* path, char* nameOut, int cap) {
    fs::Node* src = fs::resolve(path, nullptr);
    if (!src || src->isDir || !isImgName(src->name)) return false;
    fs::Node* d = avatarDir();
    if (!d) d = fs::mkdirs(paths::FACES);
    if (!d) return false;
    if (src->parent != d) {
        fs::Node* old = fs::find(d, src->name);
        if (old && old != src) fs::remove(old);
        if (!fs::copy(src, d)) return false;
    }
    scopy(nameOut, src->name, cap);
    return true;
}
}
