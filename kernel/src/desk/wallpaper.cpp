// ЫвакОС - обои: свои, нарисованные формулами (нео-брутализм в фирменных

#include "../ui/wallcolor.hpp"
#include "desk.hpp"
#include "winter_desk.hpp"
#include "../framebuffer.hpp"
#include "themes.hpp"
#include "../fs/paths.hpp"
#include "fileutil.hpp"
#include "../ui/image.hpp"
#include "../ui/glow.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"
#include "../profile.hpp"
#include "../fs/mount.hpp"
#include "../lib/lock.hpp"
#include "../lib/mutex.hpp"
#include "../lib/new.hpp"
#include "../mem/heap.hpp"
#include "../mem/pmm.hpp"
#include "../sched/sched.hpp"
#include "../update/update.hpp"

namespace yvak::desk {
namespace {
constexpr int MAX_IMG = 32;
constexpr int NGEN = 11;
const char* GEN_NAMES[NGEN] = { "Бумага", "Плакат", "Ночь", "Миллиметровка", "Синька", "Закат", "Ывак",
                                "НИИ", "Доска", "Эфир", "Разум" };
// Рисованные обои, видимые в этой сборке: обои других сборок спрятаны (profile.cpp).
int g_genMap[NGEN];
int g_ngen = -1;
int genCount() {
    if (g_ngen < 0) {
        g_ngen = 0;
        for (int i = 0; i < NGEN; ++i) if (profile::wallpaperAllowed(GEN_NAMES[i])) g_genMap[g_ngen++] = i;
    }
    return g_ngen;
}
int genAt(int k) { return (k >= 0 && k < genCount()) ? g_genMap[k] : 0; }

// Одна картинка может лежать в нескольких размерах: "Имя@1080.jpg" (tools/mkwall.py).
// В списке она одна, а файл берём по экрану.
constexpr int MAX_SIZES = 6;
fs::Node* g_img[MAX_IMG][MAX_SIZES];
int g_imgHeight[MAX_IMG][MAX_SIZES];
int g_imgSizes[MAX_IMG];
char g_imgName[MAX_IMG][48];
int g_nimg = 0;
int g_cur = 0;
Surface g_wall;
bool g_wallPending = false;           // новые обои ещё считаются

const u32 INK = 0x161B26, CREAM = 0xEFE6D3, PAPER = 0xFBF7EE, RED = 0xE04A33, NAVY = 0x24334D,
          GOLD = 0xF2B229, BLUE = 0x3D6FE0, TEAL = 0x22AFC4;

void dots(Painter& p, int w, int h, int step, Color c, float r) {
    for (int y = step / 2; y < h; y += step)
        for (int x = step / 2; x < w; x += step) p.fillCircle((float)x, (float)y, r, c);
}

void block(Painter& p, Rect r, float rad, u32 fill, int sh, int bw = 4) {
    p.fillRound(r.offset(sh, sh), rad, rgb(INK));
    p.fillRound(r, rad, rgb(fill));
    p.strokeRound(r, rad, (float)bw, rgb(INK));
}
void disc(Painter& p, float cx, float cy, float rr, u32 fill, int sh, float bw = 4) {
    p.fillCircle(cx + sh, cy + sh, rr, rgb(INK));
    p.fillCircle(cx, cy, rr, rgb(fill));
    p.strokeCircle(cx, cy, rr - bw / 2, bw, rgb(INK));
}

void drawGenerated(int k, Surface& s) {
    Painter p(s);
    int w = s.w, h = s.h;
    float u = (float)h / 1080.0f;
    auto U = [&](float v) { return (int)(v * u); };
    switch (k) {
    case 0: {
        p.fill(s.rect(), rgb(CREAM));
        dots(p, w, h, U(32), rgba(INK, 38), 1.6f * u);
        disc(p, w - U(260), h - U(330), U(300), RED, U(14), 6 * u);
        block(p, Rect(U(150), U(140), U(420), U(150)), U(18), NAVY, U(14), U(6));
        block(p, Rect(U(620), U(220), U(110), U(110)), U(16), GOLD, U(10), U(5));
        p.fillCircle((float)(w - U(560)), (float)U(220), (float)U(26), rgb(INK));
        break;
    }
    case 1: {
        p.fill(s.rect(), rgb(RED));
        float band[] = { 0.0f, (float)(h * 0.62f), (float)w, (float)(h * 0.30f), (float)w, (float)(h * 0.46f), 0.0f, (float)(h * 0.78f) };
        float sh[8];
        for (int i = 0; i < 8; i += 2) { sh[i] = band[i] + U(14); sh[i + 1] = band[i + 1] + U(14); }
        p.polygon(sh, 4, rgb(INK));
        p.polygon(band, 4, rgb(PAPER));
        disc(p, w * 0.70f, h * 0.30f, U(190), NAVY, U(14), 6 * u);
        block(p, Rect(U(140), U(120), U(90), U(560)), 0, INK, 0, 0);
        block(p, Rect(U(260), U(120), U(40), U(560)), 0, PAPER, 0, 0);
        break;
    }
    case 2: {
        p.fill(s.rect(), rgb(0x161D2B));
        dots(p, w, h, U(32), rgba(0xE9DFC9, 26), 1.6f * u);
        p.fillCircle(w - U(300) + U(14), h - U(300) + U(14), U(260), rgb(0x07090E));
        p.fillCircle(w - U(300), h - U(300), U(260), rgb(RED));
        p.strokeCircle(w - U(300), h - U(300), U(257), 6 * u, rgb(0xE9DFC9));
        p.fillCircle(U(260) + U(10), U(240) + U(10), U(80), rgb(0x07090E));
        p.fillCircle(U(260), U(240), U(80), rgb(GOLD));
        p.strokeCircle(U(260), U(240), U(78), 5 * u, rgb(0xE9DFC9));
        break;
    }
    case 3: {
        p.fill(s.rect(), rgb(PAPER));
        for (int x = 0; x < w; x += U(24)) p.vline(x, 0, h, rgba(BLUE, (x / U(24)) % 5 == 0 ? 60 : 26));
        for (int y = 0; y < h; y += U(24)) p.hline(0, y, w, rgba(BLUE, (y / U(24)) % 5 == 0 ? 60 : 26));
        block(p, Rect(w - U(560), U(160), U(360), U(360)), U(180), TEAL, U(14), U(6));
        block(p, Rect(U(180), h - U(420), U(300), U(200)), U(20), GOLD, U(14), U(6));
        block(p, Rect(U(420), h - U(300), U(260), U(120)), U(20), RED, U(14), U(6));
        break;
    }
    case 4: {
        p.fill(s.rect(), rgb(BLUE));
        int c = U(120);
        for (int y = 0; y < h; y += c)
            for (int x = 0; x < w; x += c)
                if (((x / c) + (y / c)) % 2 == 0 && (x / c) % 3 == 0) p.fill(Rect(x, y, c, c), rgba(PAPER, 34));
        disc(p, w * 0.5f, h * 0.48f, U(230), GOLD, U(16), 6 * u);
        break;
    }
    case 5: {
        for (int y = 0; y < h; ++y) {
            float t = (float)y / (float)h;
            u32 c;
            if (t < 0.55f) c = mix(rgb(0x18223A), rgb(0x4A2A44), (u32)(t / 0.55f * 255));
            else c = mix(rgb(0x4A2A44), rgb(0xE0613F), (u32)((t - 0.55f) / 0.45f * 255));
            u32* r = s.row(y);
            u32 v = c | 0xFF000000u;
            for (int x = 0; x < w; ++x) r[x] = v;
        }
        p.fillCircle(w * 0.5f, h * 1.02f, U(380), rgba(0xF6B26B, 200));
        break;
    }
    case 7: {
        // Коридор НИИ: побелка сверху, масляная зелёная краска до середины стены,
        // красная отбивка между ними. На стене инвентарная табличка, как на любой ЭВМ.
        int paint = (int)(h * 0.56f);
        p.fill(Rect(0, 0, w, paint), rgb(0xE8E4D6));
        for (int y = 0; y < paint; y += U(3)) p.hline(0, y, w, rgba(0x9A9481, (y / U(3)) % 7 == 0 ? 22 : 8));
        p.fill(Rect(0, paint, w, h - paint), rgb(0x5E7F68));
        for (int x = 0; x < w; x += U(5)) p.vline(x, paint, h - paint, rgba(0x2C3F31, (x * 7 / U(5)) % 11 == 0 ? 40 : 10));
        p.fill(Rect(0, paint - U(6), w, U(6)), rgb(0x8E2A1E));
        p.fill(Rect(0, h - U(40), w, U(40)), rgb(0x3B2A1E));
        Rect plate(w - U(520), U(130), U(380), U(150));
        p.fill(plate.offset(U(6), U(6)), rgba(0x000000, 60));
        p.fill(plate, rgb(0xC9B88A));
        p.strokeRound(plate.inset(U(8)), 0, 2 * u, rgb(0x3A2E1A));
        p.fillCircle(plate.x + U(18), plate.y + U(18), U(5), rgb(0x6B5A3A));
        p.fillCircle(plate.right() - U(18), plate.y + U(18), U(5), rgb(0x6B5A3A));
        p.fillCircle(plate.x + U(18), plate.bottom() - U(18), U(5), rgb(0x6B5A3A));
        p.fillCircle(plate.right() - U(18), plate.bottom() - U(18), U(5), rgb(0x6B5A3A));
        p.textIn(Rect(plate.x, plate.y + U(22), plate.w, U(44)), "ЭВМ Ывак-95", font((int)(34 * u), 800), rgb(0x2A2010), AL_CENTER | AL_VCENTER);
        p.textIn(Rect(plate.x, plate.y + U(66), plate.w, U(30)), "Инв. N 019-95-0001", font((int)(20 * u), 600), rgb(0x2A2010), AL_CENTER | AL_VCENTER);
        p.textIn(Rect(plate.x, plate.y + U(98), plate.w, U(30)), "Ывак Inc.  ГОСТ соблюдён", font((int)(18 * u), 500), rgb(0x4A3A20), AL_CENTER | AL_VCENTER);
        break;
    }
    case 8: {
        // Московская школа: ночное "жидкое стекло". Глубокий синий с фиолетовым, под ним
        // светящиеся пятна, внизу Москва стеклянными слоями: Спасская, МГУ, Сити, Останкино.
        // Всё крупное и спокойное: на панели 86" мелочь превращается в рябь.
        p.gradientV(s.rect(), rgb(0x0A1633), rgb(0x24154A));
        glow(s, w * 16 / 100, h * 20 / 100, U(700), 0x2E9BFF, 120);
        glow(s, w * 80 / 100, h * 18 / 100, U(640), 0xB05CFF, 105);
        glow(s, w * 55 / 100, h * 62 / 100, U(520), 0xFF4D6D, 70);
        glow(s, w * 30 / 100, h * 70 / 100, U(420), 0x2FE6C8, 60);
        // Пол: сетка в перспективу, сходится к горизонту.
        int hz = h - U(250);
        float cx = w * 0.5f;
        for (int i = -14; i <= 14; ++i)
            p.line(cx + i * U(40), (float)hz, cx + i * U(260), (float)h, 1.2f * u, rgba(0x8FD3FF, 26));
        for (int i = 1; i < 9; ++i) {
            int y = hz + (int)((h - hz) * (i * i) / 64.0f);
            p.hline(0, y, w, rgba(0x8FD3FF, 22));
        }
        p.gradientV(Rect(0, hz - U(80), w, U(80)), rgba(0x8FD3FF, 0), rgba(0x8FD3FF, 30));
        auto glass = [&](Rect r, u32 tint) {
            p.fillRoundGradientV(r, (float)U(6), rgba(tint, 70), rgba(tint, 26));
            p.strokeRound(r, (float)U(6), 1.2f * u, rgba(0xFFFFFF, 70));
            p.fill(Rect(r.x + U(6), r.y + U(6), U(3), r.h - U(12)), rgba(0xFFFFFF, 40));
        };
        // Москва-Сити: высокие стеклянные бруски справа.
        static const int CITY[][3] = { { 1340, 120, 520 }, { 1475, 95, 600 }, { 1585, 110, 470 }, { 1710, 85, 380 } };
        for (auto& c : CITY) glass(Rect(U(c[0]) * w / U(1920), hz - U(c[2]), U(c[1]), U(c[2])), 0x6FC3FF);
        // МГУ: ступенчатая башня со шпилем.
        int mx = U(980) * w / U(1920);
        glass(Rect(mx - U(170), hz - U(170), U(340), U(170)), 0xC9B6FF);
        glass(Rect(mx - U(90), hz - U(300), U(180), U(130)), 0xC9B6FF);
        glass(Rect(mx - U(45), hz - U(390), U(90), U(90)), 0xC9B6FF);
        p.line((float)mx, (float)(hz - U(390)), (float)mx, (float)(hz - U(520)), 3.0f * u, rgba(0xFFE7A8, 200));
        p.fillCircle((float)mx, (float)(hz - U(522)), (float)U(9), rgb(0xFFD36B));
        // Спасская башня: брусок, шатёр и красная звезда.
        int sx = U(520) * w / U(1920);
        glass(Rect(sx - U(70), hz - U(260), U(140), U(260)), 0xFF8A9B);
        glass(Rect(sx - U(45), hz - U(340), U(90), U(80)), 0xFF8A9B);
        float tri[6] = { (float)(sx - U(45)), (float)(hz - U(340)), (float)(sx + U(45)), (float)(hz - U(340)), (float)sx, (float)(hz - U(460)) };
        p.polygon(tri, 3, rgba(0xFF6B81, 120));
        // Углы звезды через 36 градусов, посчитаны заранее: libm в ядре нет.
        static const float RAY[10][2] = { { 0.0000f, -1.0000f }, { 0.5878f, -0.8090f }, { 0.9511f, -0.3090f }, { 0.9511f, 0.3090f }, { 0.5878f, 0.8090f }, { 0.0000f, 1.0000f }, { -0.5878f, 0.8090f }, { -0.9511f, 0.3090f }, { -0.9511f, -0.3090f }, { -0.5878f, -0.8090f } };
        float star[20];
        for (int i = 0; i < 10; ++i) {
            float r = (i & 1) ? (float)U(9) : (float)U(22);
            star[i * 2] = sx + r * RAY[i][0]; star[i * 2 + 1] = (hz - U(482)) + r * RAY[i][1];
        }
        p.polygon(star, 10, rgb(0xFF3B5C));
        p.fillCircle((float)sx, (float)(hz - U(482)), (float)U(30), rgba(0xFF3B5C, 40));
        // Останкинская башня: тонкая игла слева.
        int ox = U(190) * w / U(1920);
        float leg[6] = { (float)(ox - U(40)), (float)hz, (float)(ox + U(40)), (float)hz, (float)ox, (float)(hz - U(220)) };
        p.polygon(leg, 3, rgba(0x8FD3FF, 70));
        p.line((float)ox, (float)(hz - U(200)), (float)ox, (float)(hz - U(640)), 5.0f * u, rgba(0xE6F4FF, 150));
        glass(Rect(ox - U(22), hz - U(420), U(44), U(26)), 0x8FD3FF);
        p.fillCircle((float)ox, (float)(hz - U(645)), (float)U(5), rgb(0xFF4D6D));
        break;
    }
    case 9: {
        // Эфир: тёплый тёмный фон и волны от точки, как на шкале лампового приёмника.
        p.fill(s.rect(), rgb(0x1A1410));
        float cx = w * 0.5f, cy = h * 1.08f;
        for (int i = 1; i < 14; ++i)
            p.strokeCircle(cx, cy, U(90 * i), U(4), rgba(0xF2B229, 70 - i * 4));
        p.fillCircle(cx, cy, U(70), rgb(0xE0613F));
        for (int x = U(80); x < w - U(80); x += U(24))
            p.vline(x, U(80), (x / U(24)) % 5 == 0 ? U(26) : U(12), rgba(0xF2E6C9, 90));
        p.hline(U(80), U(80), w - U(160), rgba(0xF2E6C9, 90));
        break;
    }
    case 10: {
        // Разум: тёмная сетка и светящееся кольцо по центру, где живёт строка запроса.
        p.fill(s.rect(), rgb(0x0B0F1A));
        for (int x = 0; x < w; x += U(48)) p.vline(x, 0, h, rgba(0x4A6CF7, 14));
        for (int y = 0; y < h; y += U(48)) p.hline(0, y, w, rgba(0x4A6CF7, 14));
        for (int i = 0; i < 6; ++i)
            p.strokeCircle(w * 0.5f, h * 0.42f, U(250 + i * 6), U(3), rgba(0x7CC6FF, 60 - i * 9));
        break;
    }
    default: {
        p.fill(s.rect(), rgb(CREAM));
        dots(p, w, h, U(32), rgba(INK, 30), 1.4f * u);
        const Face* f = font(56, 800);
        int bx = w / 2 - U(260), by = h / 2 - U(220);
        block(p, Rect(bx, by, U(520), U(440)), U(40), RED, U(20), U(8));

        int sx = bx + U(110), sy = by + U(80), lw = U(54);
        p.fill(Rect(sx, sy, lw, U(280)), rgb(PAPER));
        p.fill(Rect(sx, sy + U(140), U(150), lw), rgb(PAPER));
        p.fill(Rect(sx + U(150) - lw / 2, sy + U(140), lw, U(140)), rgb(PAPER));
        p.fill(Rect(sx, sy + U(280) - lw, U(150), lw), rgb(PAPER));
        p.fill(Rect(sx + U(240), sy, lw, U(280)), rgb(PAPER));
        (void)f;
        p.textIn(Rect(0, by + U(470), w, U(70)), "ЫвакОС", fonts().giant, rgb(INK), AL_CENTER | AL_VCENTER);
        break;
    }
    }
}

void scopyName(char* d, const char* s) { int i = 0; for (; s[i] && i < 71; ++i) d[i] = s[i]; d[i] = 0; }

bool eqs(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }

// Обои с раздела EFI по требованию (на флешке они не едут модулями, см. Makefile):
// по оглавлению boot/oboi.idx заводим пустые файлы, а читаем, когда картинка нужна.
constexpr int MAX_LAZY = 96;
struct Lazy { fs::Node* f; char alias[40]; };
Lazy g_lazy[MAX_LAZY];
int g_nlazy = 0;

void registerLazy() {
    static bool done = false;
    if (done) return;
    done = true;
    static char idx[8192];
    int n = mount::readBootEsp(update::idxPath(), idx, sizeof(idx));
    if (n <= 0) return;
    fs::Node* walls = fs::mkdirs(paths::BACKGROUNDS);
    for (int i = 0; i < n && g_nlazy < MAX_LAZY;) {
        int a = i;
        while (i < n && idx[i] != '\t' && idx[i] != '\n') ++i;
        if (i >= n || idx[i] != '\t') { while (i < n && idx[i] != '\n') ++i; ++i; continue; }
        int aEnd = i++, b = i;
        while (i < n && idx[i] != '\n') ++i;
        int bEnd = i++;
        char name[96]; int k = 0;
        for (int j = b; j < bEnd && k < 95; ++j) name[k++] = idx[j];
        name[k] = 0;
        if (aEnd - a >= 40 || !k || fs::find(walls, name)) continue;
        fs::Node* f = fs::createFile(walls, name);
        if (!f) continue;
        f->flags |= fs::NF_VOLATILE;
        Lazy& L = g_lazy[g_nlazy++];
        L.f = f;
        int m = 0;
        for (int j = a; j < aEnd; ++j) L.alias[m++] = idx[j];
        L.alias[m] = 0;
    }
    klog::f("обои: с раздела EFI по требованию %d\n", g_nlazy);
}

void scanImages() {
    registerLazy();
    g_nimg = 0;
    auto addFrom = [&](fs::Node* dir) {
        if (!dir || !dir->isDir) return;
        fs::list(dir);
        for (fs::Node* c = dir->firstChild; c && g_nimg < MAX_IMG; c = c->nextSibling) {
            if (c->isDir) continue;
            // Раньше файл читали целиком прямо здесь, и всё, что больше 8 МБ,
            // в список не попадало. Теперь узнаём по имени, а читаем при показе.
            if (!isImage(c)) continue;
            char name[48];
            int k = 0, height = 0;
            const char* p = c->name;
            for (; *p && *p != '.' && *p != '@' && k < 47; ++p) name[k++] = *p;
            name[k] = 0;
            if (*p == '@') {
                for (++p; *p >= '0' && *p <= '9' && height < 100000; ++p) height = height * 10 + (*p - '0');
                if (*p != '.') height = 0;
            }
            int slot = g_nimg;
            if (height)
                for (int i = 0; i < g_nimg; ++i) if (g_imgHeight[i][0] && eqs(g_imgName[i], name)) slot = i;
            if (slot == g_nimg) {
                if (g_nimg >= MAX_IMG) break;
                g_imgSizes[slot] = 0;
                for (int j = 0; j <= k; ++j) g_imgName[slot][j] = name[j];
                ++g_nimg;
            }
            int n = g_imgSizes[slot];
            if (n >= MAX_SIZES) continue;
            g_img[slot][n] = c;
            g_imgHeight[slot][n] = height;
            g_imgSizes[slot] = n + 1;
        }
    };
    addFrom(fs::lookup(paths::BACKGROUNDS, nullptr));
    if (fs::Node* p = fs::find(homeDir(), "Картинки")) addFrom(fs::find(p, "Обои"));
}

// Что рисовать, без указателей на узлы: план уходит в поток "Обои", а файлы за это время
// могут удалить. У картинки несколько размеров, файл берём по размеру холста.
constexpr int PATH_CAP = 300;
struct Plan {
    int gen = -1;                    // номер рисованных обоев или -1
    int n = 0, fit = 0;
    int height[MAX_SIZES];
    char path[MAX_SIZES][PATH_CAP];
};

void planOf(int i, Plan& p) {
    p.gen = i >= g_nimg ? genAt(i - g_nimg) : -1;
    p.fit = cfgInt("wallpaper.fit", 0);
    p.n = p.gen < 0 ? g_imgSizes[i] : 0;
    for (int j = 0; j < p.n; ++j) {
        p.height[j] = g_imgHeight[i][j];
        fs::pathOf(g_img[i][j], p.path[j], PATH_CAP);
    }
}

// Самая маленькая версия, которая закрывает кадр целиком при любых пропорциях (ширину
// считаем 16:9). Если не хватает ни одной, берём самую большую: пусть лучше чуть мылит.
const char* pickSize(const Plan& p, int w, int h) {
    int best = -1, largest = 0;
    for (int i = 0; i < p.n; ++i) {
        int ih = p.height[i];
        if (ih > p.height[largest]) largest = i;
        if (ih * 16 / 9 >= w && ih >= h && (best < 0 || ih < p.height[best])) best = i;
    }
    return p.path[best < 0 ? largest : best];
}

// Отложенная картинка с раздела EFI: читаю без замка дерева, под ним только привязываю.
void loadLazy(const char* path) {
    int hit = -1;
    {
        MutexGuard g(fs::treeLock());
        fs::Node* f = fs::lookup(path, nullptr);
        if (!f || f->data || f->ext) return;
        for (int i = 0; i < g_nlazy; ++i) if (g_lazy[i].f == f) hit = i;
    }
    if (hit < 0) return;
    // После обновления в оглавлении полный путь (os/...), у свежей системы имя в boot.
    const char* alias = g_lazy[hit].alias;
    bool full = false;
    for (const char* c = alias; *c; ++c) full = full || *c == '/';
    char src[48];
    int k = 0;
    if (!full) for (const char* c = "boot/"; *c; ++c) src[k++] = *c;
    for (const char* c = alias; *c && k < 46; ++c) src[k++] = *c;
    src[k] = 0;
    u64 size = 0;
    u8* data = mount::loadBootEsp(src, size);
    if (!data) { klog::f("обои: %s с раздела EFI не прочиталась\n", path); return; }
    MutexGuard g(fs::treeLock());
    fs::Node* f = fs::lookup(path, nullptr);
    if (f && !f->data) fs::borrow(f, reinterpret_cast<const char*>(data), size);
    else heap::kfree(data);
}

u8* readPicture(const char* path, u64& size) {
    constexpr u64 LIMIT = 96ull << 20, PIECE = 256ull << 10;
    loadLazy(path);
    {
        MutexGuard g(fs::treeLock());
        fs::Node* f = fs::lookup(path, nullptr);
        size = f && !f->isDir ? fs::sizeOf(f) : 0;
    }
    if (!size || size > LIMIT) return nullptr;
    u8* buf = static_cast<u8*>(allocBytes(size));
    for (u64 at = 0; buf && at < size;) {
        u64 n = size - at < PIECE ? size - at : PIECE;
        MutexGuard g(fs::treeLock());
        fs::Node* f = fs::lookup(path, nullptr);
        if (!f || fs::readAt(f, at, buf + at, n) != (i64)n) { freeBytes(buf); return nullptr; }
        at += n;
    }
    return buf;
}

// Как картинка ложится на экран, как "Positioning" в KDE.
enum Fit { FIT_COVER, FIT_CONTAIN, FIT_STRETCH, FIT_CENTER };

// Поля вокруг вписанной картинки: она же, размазанная в кашу и притемнённая. Через
// крошечную копию: честное размытие 4K заняло бы секунды.
void blurredBackdrop(const Surface& src, Surface& s) {
    constexpr int TINY_W = 48, TINY_H = 27;
    Surface tiny;
    if (!tiny.alloc(TINY_W, TINY_H)) { s.clear(0xFF101418u); return; }
    scaleInto(src, tiny, true);
    scaleInto(tiny, s, true);
    tiny.release();
    for (int y = 0; y < s.h; ++y) {
        u32* r = s.row(y);
        for (int x = 0; x < s.w; ++x) r[x] = (r[x] >> 1) & 0x7F7F7Fu;
    }
}

void place(const Surface& src, Surface& s, int fit) {
    if (fit == FIT_COVER) { scaleInto(src, s, true); return; }
    if (fit == FIT_STRETCH) { scaleInto(src, s, false); return; }
    blurredBackdrop(src, s);
    int w = src.w, h = src.h;
    if (fit == FIT_CONTAIN) {
        if ((i64)src.w * s.h > (i64)src.h * s.w) { w = s.w; h = (int)((i64)src.h * s.w / src.w); }
        else { h = s.h; w = (int)((i64)src.w * s.h / src.h); }
    }
    int x0 = (s.w - w) / 2, y0 = (s.h - h) / 2;
    if (fit == FIT_CENTER) {
        // Без масштаба: лишнее обрезается, недостающее остаётся полями.
        int skipX = x0 < 0 ? -x0 : 0;
        int n = imin(w - skipX, s.w - imax(0, x0));
        for (int y = imax(0, y0); y < imin(s.h, y0 + h); ++y) {
            const u32* from = src.row(y - y0) + skipX;
            u32* to = s.row(y) + imax(0, x0);
            for (int x = 0; x < n; ++x) to[x] = from[x];
        }
        return;
    }
    Surface part;
    part.px = s.row(y0) + x0;
    part.stride = s.stride;
    part.w = w;
    part.h = h;
    part.owned = false;
    scaleInto(src, part, false);
}

void render(const Plan& plan, Surface& s) {
    if (plan.gen >= 0) { drawGenerated(plan.gen, s); return; }
    u64 size = 0;
    Surface src;
    u8* data = plan.n ? readPicture(pickSize(plan, s.w, s.h), size) : nullptr;
    if (data && decodeImage(data, size, src)) {
        place(src, s, plan.fit);
        for (int y = 0; y < s.h; ++y) { u32* r = s.row(y); for (int x = 0; x < s.w; ++x) r[x] |= 0xFF000000u; }
        src.release();
    } else drawGenerated(0, s);
    if (data) freeBytes(data);
}
}

const Surface* wallpaperSurface() { return &g_wall; }

int wallpaperLum(Rect r) {
    if (!g_wall.px) return 255;
    int k = imax(1, g_wall.scale), sum = 0, n = 0;
    for (int i = 0; i < 24; ++i) {
        int x = (r.x + r.w * (i % 6) / 6) * k, y = (r.y + r.h * (i / 6) / 4) * k;
        if (x < 0 || y < 0 || x >= g_wall.w || y >= g_wall.h) continue;
        u32 c = g_wall.row(y)[x];
        sum += (int)(((c >> 16 & 255) * 3 + (c >> 8 & 255) * 6 + (c & 255)) / 10); ++n;
    }
    return n ? sum / n : 255;
}

int wallpaperCount() { return genCount() + g_nimg; }
// Картинки идут первыми: нулевая становится обоями по умолчанию и первой плиткой в мастере.
const char* wallpaperName(int i) { return i < g_nimg ? g_imgName[i] : (i - g_nimg < genCount() ? GEN_NAMES[genAt(i - g_nimg)] : "?"); }
int wallpaperCurrent() { return g_cur; }

void refreshWallpapers() {
    scanImages();
    const char* want = cfg("wallpaper", "");
    for (int i = 0; i < wallpaperCount(); ++i) if (eqs(wallpaperName(i), want)) { g_cur = i; break; }
}

bool setWallpaperFile(fs::Node* f) {
    if (!f || f->isDir) return false;
    if (!f->data && f->ext) fs::load(f);
    if (!f->data || !isImageData((const u8*)f->data, f->size)) return false;
    fs::Node* pics = userDir("Картинки");
    fs::Node* walls = fs::find(pics, "Обои");
    if (!walls) walls = fs::mkdir(pics, "Обои");
    if (!walls) return false;
    fs::Node* target = f;
    fs::Node* sys = fs::lookup(paths::BACKGROUNDS, nullptr);
    if (f->parent != walls && f->parent != sys) {
        target = fs::find(walls, f->name);
        if (!target || target->size != f->size) {
            char nm[72];
            if (target) {
                char base[64]; int k = 0;
                for (const char* c = f->name; *c && *c != '.' && k < 60; ++c) base[k++] = *c;
                base[k] = 0;
                const char* ext = f->name + k;
                fs::uniqueName(walls, base, ext, nm, sizeof(nm));
            } else scopyName(nm, f->name);
            target = fs::copy(f, walls, nm);
            if (!target) return false;
        }
    }
    scanImages();
    for (int i = 0; i < g_nimg; ++i)
        for (int j = 0; j < g_imgSizes[i]; ++j)
            if (g_img[i][j] == target) { setWallpaper(i); return true; }
    return false;
}

namespace {
void outputKey(char* out, int output) {
    int n = 0;
    for (const char* c = "wallpaper.out"; *c; ++c) out[n++] = *c;
    out[n++] = (char)('0' + output);
    out[n] = 0;
}

// Полная просьба: холст, обои каждого монитора и подложка темы. У каждого монитора свои
// обои целиком, а не кусок одной картинки на оба экрана.
constexpr int MAX_PARTS = 8;
struct Part { int x, y, w, h; Plan plan; };
struct Order {
    int w = 0, h = 0, scale = 1, n = 0;
    bool wall = false;               // false - обои прежние, пересчитать только подложку
    MaterialSpec mat;
    Part part[MAX_PARTS];
};

void fillOrder(Order& o, bool wall) {
    o.w = (int)fb::get().width;
    o.h = (int)fb::get().height;
    o.scale = wm::pixelScale();
    o.wall = wall;
    o.mat = materialSpec();
    o.n = 0;
    if (!wall) return;
    if (fb::outputCount() <= 1) {
        Part& p = o.part[o.n++];
        p.x = p.y = 0; p.w = o.w; p.h = o.h;
        planOf(g_cur, p.plan);
        return;
    }
    for (int i = 0; i < fb::outputCount() && o.n < MAX_PARTS; ++i) {
        const auto& c = fb::output(i)->config;
        if (!c.enabled) continue;
        auto area = fb::outputPixels(i);
        Part& p = o.part[o.n++];
        p.x = area.x; p.y = area.y; p.w = c.width * area.k; p.h = c.height * area.k;
        planOf(wallpaperOn(i), p.plan);
    }
}

void renderOrder(const Order& o, Surface& s) {
    if (o.n == 1 && o.part[0].w == s.w && o.part[0].h == s.h) { render(o.part[0].plan, s); return; }
    s.clear(0xFF000000u);
    for (int i = 0; i < o.n; ++i) {
        const Part& a = o.part[i];
        Surface one;
        if (!one.alloc(a.w, a.h)) continue;
        render(a.plan, one);
        int n = imin(one.w, s.w - a.x);
        for (int y = 0; n > 0 && y < one.h && a.y + y < s.h; ++y) memcpy(s.row(a.y + y) + a.x, one.row(y), (u64)n * 4);
        one.release();
    }
}

// Цвета рабочего стола под обои: палитра считается всегда, тема берёт её, только
// если в Оформлении включено "из обоев".
void wallChanged() {
    wm::setBackground(&g_wall);
    wallcolor::Palette pal = wallcolor::analyze(g_wall.px, g_wall.w, g_wall.h, g_wall.stride);
    if (!pal.ok) return;
    setWallPalette(pal.base, pal.accent, pal.hasAccent, pal.lum);
    if (wallAccentOn() || wallDarkOn()) wm::damageAll();
}

// ---- поток "Обои": картинка в 4K разбирается и размывается полсекунды, стол её не ждёт.

constexpr int THUMBS = 64;
constexpr u64 ASYNC_MEMORY = 256ull << 20;
struct Thumb { char name[48]; int w, h; u8 state; u64 used; Plan* plan; Surface s; };   // 0 пусто, 1 ждёт, 2 в работе, 3 готово
Lock g_jobLock;
Order g_order;                       // свежая просьба, старую затирает
volatile bool g_wanted = false, g_ready = false, g_blurring = false;
volatile u32 g_seq = 0;
u32 g_readySeq = 0;
Surface g_newWall, g_newMat;
bool g_newHasWall = false;
Thumb g_thumb[THUMBS];
volatile u32 g_thumbSeq = 0;
int g_thread = -1;

bool runOrder() {
    static Order o;                  // планы с путями велики для стека
    u32 seq;
    {
        Guard g(g_jobLock);
        if (!g_wanted || g_ready) return false;
        o = g_order;
        g_blurring = !o.wall;
        seq = g_seq;
        g_wanted = false;
    }
    Surface wall, mat;
    bool ok = true;
    if (o.wall) {
        ok = wall.alloc(o.w, o.h);
        if (ok) { wall.scale = o.scale; renderOrder(o, wall); }
    }
    // Подложка стекла нужна с обоев. Прежние обои меняет только поток интерфейса, и он
    // не тронет их, пока просьба не закончена.
    if (ok && seq == g_seq && o.mat.kind != MAT_NONE && mat.alloc(o.w, o.h)) {
        mat.scale = o.scale;
        if (!buildMaterial(o.mat, o.wall ? &wall : &g_wall, mat)) mat.release();
    }
    Guard g(g_jobLock);
    g_blurring = false;
    if (seq != g_seq || !ok) { wall.release(); mat.release(); return true; }
    g_newWall = wall; g_newMat = mat; g_newHasWall = o.wall;
    g_readySeq = seq;
    g_ready = true;
    return true;
}

bool runThumb() {
    Thumb* t = nullptr;
    {
        Guard g(g_jobLock);
        for (Thumb& c : g_thumb) if (c.state == 1 && (!t || c.used < t->used)) t = &c;
        if (!t) return false;
        t->state = 2;
    }
    Surface s;
    // Рисованные обои в такой мелочи забивает обводка: рисую вчетверо крупнее и уменьшаю.
    int up = t->plan->gen >= 0 ? 4 : 1;
    Surface big;
    if (s.alloc(t->w, t->h)) {
        if (up > 1 && big.alloc(t->w * up, t->h * up)) { render(*t->plan, big); scaleInto(big, s, true); big.release(); }
        else render(*t->plan, s);
    }
    Guard g(g_jobLock);
    delete t->plan;
    t->plan = nullptr;
    t->s = s;
    t->state = 3;
    g_thumbSeq = g_thumbSeq + 1;
    return true;
}

[[noreturn]] void wallThread() {
    for (;;) if (!runOrder() && !runThumb()) sched::nap(20);
}

bool startThread() {
    if (g_thread >= 0) return true;
    g_thread = sched::create(wallThread, 256 * 1024);
    if (g_thread < 0) return false;
    sched::setName(g_thread, "Обои");
    sched::setAnyCpu(g_thread);
    return true;
}

void redrawSync() {
    static Order o;
    g_wall.scale = wm::pixelScale();
    { Guard g(g_jobLock); g_seq = g_seq + 1; g_wanted = false; }
    while (g_blurring) sched::nap(2);        // поток читает старые обои, менять холст рано
    g_wallPending = false;
    if (!g_wall.resize((int)fb::get().width, (int)fb::get().height)) return;
    if (wallSceneOn()) paintWallScene(g_wall, iclamp(cfgInt("wall.scene", 0), 0, SCENE_COUNT - 1));
    else { fillOrder(o, true); renderOrder(o, g_wall); }
    rebuildMaterial(&g_wall);
    wallChanged();
}

void askOrder(bool wall) {
    static Order o;
    fillOrder(o, wall);
    Guard g(g_jobLock);
    g_order = o;
    g_seq = g_seq + 1;
    g_wanted = true;
}

void redrawWallpaper() {
    bool sizeSame = g_wall.px && g_wall.w == (int)fb::get().width && g_wall.h == (int)fb::get().height && g_wall.scale == wm::pixelScale();
    // Сцены рисуются быстро и на всех ядрах, а при смене режима старый холст не годится.
    if (!sizeSame || wallSceneOn() || pmm::freeBytes() < ASYNC_MEMORY || !startThread()) { redrawSync(); return; }
    g_wallPending = true;
    askOrder(true);
}
}

void wallpaperTick() {
    if (!g_ready) return;
    Surface oldWall, oldMat, mat;
    bool wall, fresh;
    {
        Guard g(g_jobLock);
        fresh = g_readySeq == g_seq;
        wall = g_newHasWall;
        mat = g_newMat;
        if (wall) oldWall = g_newWall;
        g_newWall = Surface(); g_newMat = Surface();
        g_ready = false;
    }
    // Пока считали, сменился режим экрана или выбор: в работе уже новая просьба.
    if (!fresh || (wall && (oldWall.w != g_wall.w || oldWall.h != g_wall.h)) || (mat.px && (mat.w != g_wall.w || mat.h != g_wall.h))) {
        oldWall.release(); mat.release();
        return;
    }
    if (wall) { Surface t = g_wall; g_wall = oldWall; oldWall = t; g_wallPending = false; }
    adoptMaterial(mat);
    if (wall) wallChanged();
    oldWall.release();
}

const Surface* wallpaperThumbReady(int i, int w, int h) {
    int k = wm::pixelScale();
    w *= k; h *= k;
    const char* name = wallpaperName(i);
    static u64 clock = 0;
    Guard g(g_jobLock);
    Thumb* free = nullptr;
    for (Thumb& t : g_thumb) {
        if (t.state && t.w == w && t.h == h && eqs(t.name, name)) {
            if (t.state == 3) t.used = ++clock;
            return t.state == 3 && t.s.px ? &t.s : nullptr;
        }
        if (t.state == 1 || t.state == 2) continue;
        if (!free || (free->state && (!t.state || t.used < free->used))) free = &t;
    }
    if (!free || !startThread()) return nullptr;
    Plan* plan = new Plan();
    if (!plan) return nullptr;
    planOf(i, *plan);
    plan->fit = FIT_COVER;
    free->s.release();
    int n = 0;
    for (; name[n] && n < 47; ++n) free->name[n] = name[n];
    free->name[n] = 0;
    free->w = w; free->h = h; free->plan = plan;
    free->used = ++clock;
    free->state = 1;
    return nullptr;
}

u32 wallpaperThumbSeq() { return g_thumbSeq; }

void setWallpaper(int i) {
    if (i < 0 || i >= wallpaperCount()) i = 0;
    g_cur = i;
    setCfgInt("wall.scene", 0);        // выбрали картинку - живая сцена уходит
    setCfg("wallpaper", wallpaperName(i));
    redrawWallpaper();
}

int wallpaperOn(int output) {
    if (output < 0 || output == fb::primaryOutput() || output >= fb::outputCount() || cfgInt("wallpaper.all", 0)) return g_cur;
    char key[24];
    outputKey(key, output);
    const char* want = cfg(key, "");
    for (int i = 0; *want && i < wallpaperCount(); ++i) if (eqs(wallpaperName(i), want)) return i;
    return g_cur;
}

void setWallpaperOn(int output, int i) {
    if (output < 0 || output == fb::primaryOutput() || output >= fb::outputCount()) { setWallpaper(i); return; }
    char key[24];
    outputKey(key, output);
    setCfg(key, wallpaperName(i < 0 || i >= wallpaperCount() ? 0 : i));
    redrawWallpaper();
}

void wallpaperThumb(int i, Surface& out, int w, int h) {
    static Plan plan;
    if (!out.resize(w, h)) return;
    planOf(i, plan);
    plan.fit = FIT_COVER;
    render(plan, out);
}

void themeMaterialChanged() {
    MaterialSpec m = materialSpec();
    bool same = g_wall.px && g_wall.w == (int)fb::get().width && g_wall.h == (int)fb::get().height;
    if (m.kind == MAT_NONE || !same || pmm::freeBytes() < ASYNC_MEMORY || !startThread()) {
        // Подложка не нужна или считать негде: сразу. Обои из очереди остаются в очереди.
        rebuildMaterial(g_wall.px ? &g_wall : nullptr);
        if (g_wallPending) askOrder(true);
        return;
    }
    if (m.kind != adoptedMaterial()) wm::setMaterial(nullptr);
    askOrder(g_wallPending);
}

void wallpaperRedraw() { redrawWallpaper(); }

void initWallpaper() {
    scanImages();
    const char* want = cfg("wallpaper", "");
    // Раньше первый же запуск сам записывал в профиль "Бумагу", хотя никто её не
    // выбирал. Такую запись считаем пустой, иначе новые обои не покажутся никому.
    if (!cfgInt("wall.default2", 0)) {
        if (eqs(want, "Бумага")) want = "";
        setCfgInt("wall.default2", 1);
    }
    // Обоев несколько, а в папке они лежат по алфавиту: без выбора берём фирменные.
    if (!*want) want = "Шестерёнки";
    int idx = 0;
    for (int i = 0; i < wallpaperCount(); ++i) if (eqs(wallpaperName(i), want)) { idx = i; break; }
    g_cur = idx;
    setCfg("wallpaper", wallpaperName(idx));
    redrawSync();
}
}
