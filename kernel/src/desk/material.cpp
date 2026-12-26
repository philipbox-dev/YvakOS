// ЫвакОС - подложки тем: стекло, дерево, бумага и прочее. Считаются один раз на
// весь экран при смене темы или обоев, в кадре уже ничего не считается.
#include "applist.hpp"
#include "../framebuffer.hpp"
#include "fileutil.hpp"
#include "themes.hpp"
#include "../ui/image.hpp"

namespace yvak::desk {
namespace {
Surface g_mat;
int g_matKind = MAT_NONE;

// Шум на решётке: дерево и бумагу без него не изобразить, а таскать картинки в
// ядре жалко. Fixed point, чтобы на 4K укладываться в доли секунды.
u32 hash2(int x, int y) {
    u32 h = (u32)x * 374761393u + (u32)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

// 0..255, x и y в 1/256 клетки.
u32 noise(int x, int y) {
    int xi = x >> 8, yi = y >> 8;
    u32 fx = (u32)x & 255, fy = (u32)y & 255;
    // Кривая сглаживания, иначе видна решётка.
    fx = fx * fx * (765 - 2 * fx) >> 16;
    fy = fy * fy * (765 - 2 * fy) >> 16;
    u32 a = hash2(xi, yi) & 255, b = hash2(xi + 1, yi) & 255;
    u32 c = hash2(xi, yi + 1) & 255, d = hash2(xi + 1, yi + 1) & 255;
    u32 top = a * (256 - fx) + b * fx;
    u32 bot = c * (256 - fx) + d * fx;
    return (top * (256 - fy) + bot * fy) >> 16;
}

u32 lerp3(u32 a, u32 b, u32 k) {
    u32 r = (((a >> 16) & 255) * (255 - k) + ((b >> 16) & 255) * k) / 255;
    u32 g = (((a >> 8) & 255) * (255 - k) + ((b >> 8) & 255) * k) / 255;
    u32 bl = ((a & 255) * (255 - k) + (b & 255) * k) / 255;
    return 0xFF000000u | r << 16 | g << 8 | bl;
}

u32 shade(u32 c, int d) {
    int r = (int)((c >> 16) & 255) + d, g = (int)((c >> 8) & 255) + d, b = (int)(c & 255) + d;
    return 0xFF000000u | (u32)iclamp(r, 0, 255) << 16 | (u32)iclamp(g, 0, 255) << 8 | (u32)iclamp(b, 0, 255);
}

// Дощечки вдоль экрана: у каждой свой сдвиг волокон и оттенок, между ними щель.
void wood(Surface& s) {
    constexpr int PLANK = 180;
    for (int y = 0; y < s.h; ++y) {
        u32* row = s.row(y);
        int plank = y / PLANK, py = y % PLANK;
        int ox = (int)(hash2(plank, 7) & 0xFFFF);
        int tone = (int)(hash2(plank, 3) & 31) - 15;
        for (int x = 0; x < s.w; ++x) {
            int wx = x + ox;
            // Волокна длинные вдоль x и частые поперёк: разный масштаб по осям.
            u32 warp = noise(wx * 3, py * 14 + plank * 4096);
            u32 grain = noise(wx * 2 + (int)warp * 40, py * 60 + (int)warp * 90);
            u32 fine = noise(wx * 12, py * 260);
            u32 k = (u32)iclamp((int)(grain * 3 / 4 + fine / 4), 0, 255);
            u32 c = shade(lerp3(0x5C3519, 0xA9713C, k), tone);
            if (py < 2) c = shade(c, -70);
            else if (py == 2) c = shade(c, 22);
            row[x] = c;
        }
    }
}

void paper(Surface& s) {
    for (int y = 0; y < s.h; ++y) {
        u32* row = s.row(y);
        for (int x = 0; x < s.w; ++x) {
            int d = (int)(noise(x * 90, y * 90) >> 4) - 8 + ((int)(noise(x * 7, y * 7) >> 5) - 4);
            row[x] = shade(0xF3EAD4, d);
        }
    }
}

void linen(Surface& s) {
    for (int y = 0; y < s.h; ++y) {
        u32* row = s.row(y);
        for (int x = 0; x < s.w; ++x) {
            int warp = (x & 3) == 0 ? -10 : 0, weft = (y & 3) == 0 ? -10 : 0;
            int d = warp + weft + (int)(noise(x * 40, y * 5) >> 5) + (int)(noise(x * 5, y * 40) >> 5) - 8;
            row[x] = shade(0xB9B09B, d);
        }
    }
}

// Саржевое плетение 2x2: ступеньки по диагонали дают узнаваемый рисунок.
void carbon(Surface& s) {
    constexpr int CELL = 6;
    for (int y = 0; y < s.h; ++y) {
        u32* row = s.row(y);
        for (int x = 0; x < s.w; ++x) {
            int cx = x / CELL, cy = y / CELL;
            bool over = ((cx + cy) & 3) < 2;
            int along = over ? x % CELL : y % CELL;
            row[x] = shade(0x17181B, over ? 18 - along * 2 : 4 - along);
        }
    }
}

void metal(Surface& s) {
    for (int y = 0; y < s.h; ++y) {
        u32* row = s.row(y);
        for (int x = 0; x < s.w; ++x) row[x] = shade(0x8D939B, (int)(noise(x * 2, y * 200) >> 3) - 16);
    }
}

bool loadImage(Surface& s, const char* path) {
    fs::Node* f = path[0] ? fs::resolve(path, nullptr) : nullptr;
    if (!f || f->isDir) return false;
    int len = 0;
    char* data = readAll(f, &len);
    if (!data) return false;
    Surface src;
    bool ok = decodeImage((const u8*)data, (u64)len, src);
    freeBytes(data);
    if (!ok) return false;
    scaleInto(src, s, true);
    src.release();
    return true;
}
}

MaterialSpec materialSpec() {
    MaterialSpec m;
    m.kind = theme().material;
    m.blur = theme().blur;
    if (const ThemeSpec* sp = themeSpec()) {
        int n = 0;
        for (; sp->image[n] && n < (int)sizeof(m.image) - 1; ++n) m.image[n] = sp->image[n];
        m.image[n] = 0;
    }
    return m;
}

// Без оглядки на текущую тему: зовётся и из потока "Обои".
bool buildMaterial(const MaterialSpec& m, const Surface* wall, Surface& out) {
    switch (m.kind) {
    case MAT_GLASS:
        if (!wall || !wall->px) return false;
        blurInto(*wall, out, 4, imax(1, m.blur / 2));
        return true;
    case MAT_WOOD:   wood(out); return true;
    case MAT_PAPER:  paper(out); return true;
    case MAT_LINEN:  linen(out); return true;
    case MAT_CARBON: carbon(out); return true;
    case MAT_METAL:  metal(out); return true;
    // Картинку из темы могли удалить: без подложки лучше, чем чёрный экран.
    case MAT_IMAGE:  return loadImage(out, m.image);
    default: return false;
    }
}

int adoptedMaterial() { return g_matKind; }

void adoptMaterial(Surface& ready) {
    if (!ready.px) { g_matKind = MAT_NONE; wm::setMaterial(nullptr); return; }
    Surface old = g_mat;
    g_mat = ready;
    ready = Surface();
    g_matKind = theme().material;
    wm::setMaterial(&g_mat);
    old.release();
}

void rebuildMaterial(Surface* wall) {
    MaterialSpec m = materialSpec();
    g_matKind = MAT_NONE;
    g_mat.scale = wm::pixelScale();
    if (m.kind == MAT_NONE || !g_mat.resize((int)fb::get().width, (int)fb::get().height) || !buildMaterial(m, wall, g_mat)) {
        wm::setMaterial(nullptr);
        return;
    }
    g_matKind = m.kind;
    wm::setMaterial(&g_mat);
}
}
