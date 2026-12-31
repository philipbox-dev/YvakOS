// ЫвакОС - гаджеты Aurora и Zen и круги на воде (см. edition.hpp).
#include "edition.hpp"
#include "winter_desk.hpp"
#include "../audio/audio.hpp"
#include "../drivers/hwinfo.hpp"
#include "../drivers/rtc.hpp"
#include "../lib/string.h"
#include "../mem/meminfo.hpp"
#include "../ui/image.hpp"

namespace yvak::desk {
const Surface* wallpaperSurface();

namespace {
constexpr float PI = 3.1415927f, TAU = 6.2831853f;
constexpr Color white(u32 a) { return rgba(0xFFFFFF, a); }

float smooth(float t) { t = fclamp(t, 0, 1); return t * t * (3 - 2 * t); }

// Круг с градиентом сверху вниз: скруглённый квадрат с радиусом в половину стороны.
void disc(Painter& p, float cx, float cy, float r, Color top, Color bottom) {
    int d = (int)(r * 2 + 0.5f);
    p.fillRoundGradientV(Rect((int)(cx - r + 0.5f), (int)(cy - r + 0.5f), d, d), d / 2.0f, top, bottom);
}

void ray(Painter& p, float cx, float cy, float turn, float from, float to, float w, Color c) {
    float a = turn * TAU, s = sinf_(a), k = -cosf_(a);
    p.line(cx + s * from, cy + k * from, cx + s * to, cy + k * to, w, c);
}

// Выпуклое стекло поверх циферблата: светлый полумесяц сверху.
void dome(Painter& p, float cx, float cy, float r) {
    // Построчно, чтобы блик таял к середине, а не обрывался линией.
    float R = r * 0.93f;
    int rows = (int)(r * 0.95f);
    for (int i = 0; i < rows; ++i) {
        float v = i / (float)rows, dy = R - i - 0.5f, sag = 1 - v * v * 0.25f;
        float half = sqrtf_(fmaxf_(0, R * R - dy * dy)) * sag;
        p.fill(Rect((int)(cx - half), (int)(cy - R) + i, (int)(half * 2), 1), white((u32)(96 * (1 - v) * (1 - v) + 6 * (1 - v))));
    }
    p.arc(cx, cy, r * 0.9f, r * 0.03f, PI * 0.75f, PI * 1.25f, white(110));
}

void chromeRim(Painter& p, float cx, float cy, float r) {
    p.shadow(Rect((int)(cx - r), (int)(cy - r), (int)(r * 2), (int)(r * 2)), r, 9, rgba(0x000A16, 170), 2);
    disc(p, cx, cy, r, rgb(0xFBFDFE), rgb(0x7D909D));
    disc(p, cx, cy, r - 3, rgb(0x72838F), rgb(0xE9F0F4));
    disc(p, cx, cy, r - 6, rgb(0x31424E), rgb(0x5E717E));
}

// --- Aurora: стеклянные часы -------------------------------------------------
void clockPaint(Painter& p, Rect r, void*) {
    rtc::DateTime d = rtc::local();
    float R = imin(r.w, r.h) / 2.0f - 12, cx = r.x + r.w / 2.0f, cy = r.y + r.h / 2.0f - 2;
    chromeRim(p, cx, cy, R);
    float f = R - 8;
    disc(p, cx, cy, f, rgb(0xFFFFFF), rgb(0xBFDDEB));
    for (int k = 0; k < 60; ++k) ray(p, cx, cy, k / 60.0f, f * (k % 5 ? 0.93f : 0.86f), f * 0.97f, k % 5 ? 1.0f : 2.4f, rgba(0x173247, k % 5 ? 120 : 230));
    const Face* num = font(iclamp((int)(f * 0.21f), 12, 30), 600);
    for (int k = 1; k <= 12; ++k) {
        float a = k / 12.0f * TAU;
        char s[4]; numToText(k, s);
        p.textIn(Rect((int)(cx + sinf_(a) * f * 0.7f) - 20, (int)(cy - cosf_(a) * f * 0.7f) - 16, 40, 32), s, num, rgb(0x1B3A50), AL_CENTER | AL_VCENTER);
    }
    char day[4]; numToText(d.day, day);
    Rect box((int)cx - 15, (int)(cy + f * 0.3f), 30, 20);
    p.fillRound(box, 4, rgba(0x0E3A56, 210));
    p.textIn(box, day, fonts().bold, rgb(0xE7F8FF), AL_CENTER | AL_VCENTER);
    float h = (d.hour % 12 + d.minute / 60.0f) / 12, m = (d.minute + d.second / 60.0f) / 60, s = d.second / 60.0f;
    ray(p, cx + 1.5f, cy + 2.5f, h, -f * 0.12f, f * 0.5f, f * 0.085f, rgba(0x000000, 50));
    ray(p, cx + 1.5f, cy + 2.5f, m, -f * 0.12f, f * 0.78f, f * 0.06f, rgba(0x000000, 50));
    ray(p, cx, cy, h, -f * 0.12f, f * 0.5f, f * 0.085f, rgb(0x16303F));
    ray(p, cx, cy, m, -f * 0.12f, f * 0.78f, f * 0.06f, rgb(0x16303F));
    ray(p, cx, cy, s, -f * 0.2f, f * 0.84f, 1.8f, rgb(0xE2502F));
    p.fillCircle(cx, cy, f * 0.075f, rgb(0xE2502F));
    p.fillCircle(cx - 1, cy - 1, f * 0.03f, white(200));
    dome(p, cx, cy, f);
}

// --- Aurora: приборы процессора и памяти ---------------------------------------
struct Gauges { float cpu, ram; bool shown; };

void gaugesTick(void* st) {
    Gauges& g = *(Gauges*)st;
    u64 total = meminfo::total();
    float cpu = (float)hw::loadNow(), ram = total ? (float)(meminfo::used() * 1000 / total) / 10 : 0;
    // Память сразу настоящая: с нуля прибор первые секунды показывал бы неправду.
    if (!g.shown) { g.shown = true; g.ram = ram; }
    // Стрелка тяжёлая: догоняет значение за секунду, а не прыгает.
    g.cpu += (cpu - g.cpu) * 0.22f;
    g.ram += (ram - g.ram) * 0.22f;
}

void gauge(Painter& p, float cx, float cy, float R, float pct, const char* name) {
    constexpr float FROM = -0.375f, SPAN = 0.75f;      // доли оборота: дуга снизу открыта
    chromeRim(p, cx, cy, R);
    float f = R - 7;
    disc(p, cx, cy, f, rgb(0x24455B), rgb(0x061019));
    for (int i = 0; i <= 40; ++i) {
        float at = i / 40.0f;
        Color c = at > 0.85f ? rgb(0xFF6A48) : at > 0.65f ? rgb(0xFFD15C) : rgb(0x74E0FF);
        bool lit = at * 100 <= pct + 0.5f;
        ray(p, cx, cy, FROM + at * SPAN, f * (i % 5 ? 0.82f : 0.74f), f * 0.92f, i % 5 ? 1.6f : 2.6f, withAlpha(c, lit ? 255 : 70));
    }
    float t = FROM + fclamp(pct, 0, 100) / 100 * SPAN;
    ray(p, cx + 1, cy + 2, t, -f * 0.16f, f * 0.7f, f * 0.07f, rgba(0x000000, 120));
    ray(p, cx, cy, t, -f * 0.16f, f * 0.7f, f * 0.055f, rgb(0xFF7A45));
    disc(p, cx, cy, f * 0.16f, rgb(0xE8EFF3), rgb(0x6F818D));
    char s[8]; numToText((int)(pct + 0.5f), s);
    int k = (int)strlen(s); s[k++] = '%'; s[k] = 0;
    // Обе строки стоят выше нижнего блика стекла (dome): на малом приборе подпись на него налезала.
    auto line = [&](float at, const char* text, const Face* face, Color c) {
        constexpr int H = 30;
        p.textIn(Rect((int)(cx - f), (int)(cy + f * at) - H / 2, (int)(f * 2), H), text, face, c, AL_CENTER | AL_VCENTER);
    };
    line(0.33f, s, font(iclamp((int)(f * 0.27f), 11, 28), 700), rgb(0xEFFBFF));
    line(0.6f, name, font(iclamp((int)(f * 0.21f), 9, 14), 500), rgba(0xBFE9FA, 220));
    dome(p, cx, cy, f);
}

void gaugesPaint(Painter& p, Rect r, void* st) {
    const Gauges& g = *(Gauges*)st;
    float big = imin(r.h / 2 - 10, r.w * 32 / 100), small = big * 0.68f;
    gauge(p, r.right() - small - 10, r.bottom() - small - 14, small, g.ram, "Память");
    gauge(p, r.x + big + 10, r.y + big + 6, big, g.cpu, "ЦП");
}

bool gaugesClick(Rect, int, int, void*) { launch("taskmgr"); return true; }

// --- Aurora: слайды -------------------------------------------------------------
// Кадр один на систему: картинку большого разрешения дважды в памяти держать незачем.
struct Slides { int at; int wait; };
Surface g_slide;
int g_slideAt = -1;

bool pictureFile(fs::Node* f) {
    if (f->isDir || f->name[0] == '.') return false;
    int n = (int)strlen(f->name);
    auto ends = [&](const char* e) { int k = (int)strlen(e); return n > k && !strcmp(f->name + n - k, e); };
    return ends(".jpg") || ends(".jpeg") || ends(".png") || ends(".JPG") || ends(".PNG");
}

fs::Node* userPicture(int i, int& total) {
    fs::Node* dir = userDir("Картинки");
    fs::Node* got = nullptr;
    total = 0;
    if (!dir) return nullptr;
    fs::list(dir);
    for (fs::Node* c = dir->firstChild; c; c = c->nextSibling) if (pictureFile(c) && total++ == i) got = c;
    return got;
}

void loadSlide(int at) {
    constexpr int W = 520, H = 340;
    constexpr u64 LIMIT = 12ull << 20;
    int total = 0;
    userPicture(-1, total);
    g_slideAt = at;
    if (!total) { wallpaperThumb((wallpaperCurrent() + 1 + at) % imax(1, wallpaperCount()), g_slide, W, H); return; }
    fs::Node* f = userPicture(at % total, total);
    u64 size = f ? fs::sizeOf(f) : 0;
    if (!size || size > LIMIT) return;
    u8* buf = static_cast<u8*>(allocBytes(size));
    if (!buf) return;
    Surface src;
    if (fs::readAt(f, 0, buf, size) == (i64)size && decodeImage(buf, size, src) && g_slide.resize(W, H)) scaleInto(src, g_slide, true);
    src.release();
    freeBytes(buf);
}

void slidesTick(void* st) {
    constexpr int EVERY_S = 15;
    Slides& s = *(Slides*)st;
    if (++s.wait >= EVERY_S) { s.wait = 0; ++s.at; }
}

void slidesPaint(Painter& p, Rect r, void* st) {
    const Slides& s = *(Slides*)st;
    if (g_slideAt != s.at || !g_slide.px) loadSlide(s.at);
    Rect f = r.inset(10);
    p.shadow(f, 6, 8, rgba(0x000A16, 190), 2);
    p.fillRoundGradientV(f, 6, white(235), rgba(0xC8DDE8, 235));
    p.strokeRound(f, 6, 2, rgba(0x0B2A40, 150));
    Rect in = f.inset(7);
    if (g_slide.px) p.blitScaled(g_slide, in);
    p.strokeRound(in, 0, 2, rgba(0x000000, 90));
    // Косой блик, как на фотографии под стеклом.
    float q[8] = { (float)in.x, (float)in.y, in.x + in.w * 0.62f, (float)in.y, in.x + in.w * 0.34f, (float)in.bottom(), (float)in.x, (float)in.bottom() };
    p.polygon(q, 4, white(26));
}

bool slidesClick(Rect r, int x, int y, void* st) {
    if (!r.inset(17).contains(x, y)) return false;
    Slides& s = *(Slides*)st;
    ++s.at; s.wait = 0;
    return true;
}

// --- Zen: дыхание ----------------------------------------------------------------
void breathPaint(Painter& p, Rect r, void*) {
    int ms = (int)(wm::nowMs() % BREATH_MS);
    float R = imin(r.w, r.h - 34) / 2.0f - 6;
    paintBreath(p, r.x + r.w / 2.0f, r.y + 6 + R, R, ms);
    skin::haloText(p, Rect(r.x, r.bottom() - 32, r.w, 26), breathWord(ms), fonts().sub, AL_CENTER | AL_VCENTER);
}
bool breathClick(Rect, int, int, void*) { launch("pause"); return true; }

// --- Zen: чай --------------------------------------------------------------------
struct Sort { const char* name; int sec; u32 color; };
constexpr Sort TEAS[] = {
    { "Зелёный, 2 минуты", 120, 0xB9C46A }, { "Улун, 3 минуты", 180, 0xD9A84E },
    { "Чёрный, 4 минуты", 240, 0xA9522B }, { "Травы, 6 минут", 360, 0xC9B45A },
};
constexpr int NTEA = sizeof(TEAS) / sizeof(TEAS[0]);
struct Tea { int sort; u64 end; bool done; };

void teaTick(void* st) {
    Tea& t = *(Tea*)st;
    if (!t.end || wm::nowMs() < t.end) return;
    t.end = 0; t.done = true;
    notifySound(audio::SND_DONE);
    notify("Чай готов", "Заварка больше не нужна, можно пить.", "coffee", N_OK);
}

void teaPaint(Painter& p, Rect r, void* st) {
    const Tea& t = *(Tea*)st;
    const Theme& th = theme();
    const Sort& s = TEAS[t.sort];
    Rect card = r.inset(13);
    p.shadow(card, 26, 11, rgba(0x2B4A3E, 80), 2);
    p.fillRound(card, 26, rgba(0xFBFAF2, 226));
    float cx = r.x + r.w / 2.0f, top = r.y + r.h * 0.36f, w = r.w * 0.24f, h = r.h * 0.23f;
    u64 now = wm::nowMs();
    float left = t.end ? (float)(t.end - now) / (s.sec * 1000.0f) : 0, brewed = t.end ? 1 - left : t.done ? 1.0f : 0.0f;
    // Пар поднимается, пока чай заваривается или ещё горячий.
    if (t.end || t.done) for (int k = 0; k < 3; ++k) {
        float ph = (float)((now / 10 + (u64)k * 130) % 400) / 400, x0 = cx + (k - 1) * w * 0.5f;
        for (int i = 0; i < 9; ++i) {
            float u = i / 9.0f, y = top - 6 - (ph * 0.5f + u) * r.h * 0.15f;
            p.fillCircle(x0 + sinf_(u * 5 + ph * TAU) * 4, y, 2.6f - u, rgba(0x7F9A8C, (u32)(70 * (1 - u) * (1 - ph * 0.6f))));
        }
    }
    // Чашка: чаша из строк, темнеет вместе с заваркой.
    p.fillCircle(cx, top + h + 5, w * 0.5f, rgba(0x2B4A3E, 24));
    p.fillRound(Rect((int)(cx - w * 1.15f), (int)(top + h), (int)(w * 2.3f), 6), 3, rgb(0x8A7558));
    for (int y = 0; y < (int)h; ++y) {
        float v = y / h, half = w * sqrtf_(fmaxf_(0, 1 - v * v * 0.78f));
        p.fill(Rect((int)(cx - half), (int)top + y, (int)(half * 2), 1), mix(rgb(0xB9D3C4), rgb(0x5F8F7B), (u32)(v * 230)));
    }
    Color liquor = mix(rgb(0xE9EFD9), rgb(s.color), (u32)(brewed * 255));
    p.fillRound(Rect((int)(cx - w), (int)top - 5, (int)(w * 2), 11), 5.5f, rgb(0xDCEBE1));
    p.fillRound(Rect((int)(cx - w) + 4, (int)top - 3, (int)(w * 2) - 8, 7), 3.5f, liquor);
    if (t.end) {
        int sec = (int)((t.end - now + 999) / 1000);
        char c[8]; c[0] = (char)('0' + sec / 60); c[1] = ':'; c[2] = (char)('0' + sec % 60 / 10); c[3] = (char)('0' + sec % 10); c[4] = 0;
        p.textIn(Rect(r.x, r.bottom() - 82, r.w, 34), c, font(26, 600), th.text, AL_CENTER | AL_VCENTER);
        Rect line((int)(cx - r.w * 0.3f), r.bottom() - 44, (int)(r.w * 0.6f), 4);
        p.fillRound(line, 2, rgba(0x47665A, 40));
        p.fillRound(Rect(line.x, line.y, imax(4, (int)(line.w * brewed)), 4), 2, th.accent);
        return;
    }
    p.textIn(Rect(r.x, r.bottom() - 82, r.w, 26), t.done ? "Готово" : "Заварить", fonts().sub, th.accent, AL_CENTER | AL_VCENTER);
    p.textIn(Rect(r.x + 10, r.bottom() - 54, r.w - 20, 22), s.name, fonts().small, th.textDim, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
}

// Чашка запускает и сбрасывает, строка с названием меняет сорт.
bool teaClick(Rect r, int, int y, void* st) {
    Tea& t = *(Tea*)st;
    if (y > r.bottom() - 56 && !t.end) { t.sort = (t.sort + 1) % NTEA; t.done = false; return true; }
    if (t.end) t.end = 0;
    else t.end = wm::nowMs() + (u64)TEAS[t.sort].sec * 1000;
    t.done = false;
    return true;
}

// --- Zen: сад камней -----------------------------------------------------------------
struct Garden { int n; struct { float x, y, r; } s[6]; };
constexpr int MAX_STONES = 6;

void gardenInit(void* st) {
    Garden& g = *(Garden*)st;
    g.n = 3;
    g.s[0] = { 0.28f, 0.58f, 0.13f }; g.s[1] = { 0.40f, 0.46f, 0.075f }; g.s[2] = { 0.76f, 0.34f, 0.10f };
}

// Песок считается по точкам: у камней борозды кольцами, дальше прямые, между ними плавно.
void gardenPaint(Painter& p, Rect r, void* st) {
    const Garden& g = *(Garden*)st;
    Rect f = r.inset(12);
    p.shadow(f, 14, 10, rgba(0x2B4A3E, 90), 2);
    p.fillRound(f, 14, rgb(0x8C7B5E));
    p.fillRoundGradientV(f.inset(1), 13, rgb(0xA8967A), rgb(0x83724F));
    Rect in = f.inset(8);
    static Surface sand;
    int k = p.pixelScale();
    if (!sand.resize(in.w * k, in.h * k)) return;
    sand.scale = k;
    float H = (float)in.h;
    for (int y = 0; y < sand.h; ++y) {
        u32* row = sand.row(y);
        for (int x = 0; x < sand.w; ++x) {
            float px = (float)x / k, py = (float)y / k, best = 1e9f;
            for (int i = 0; i < g.n; ++i) {
                float dx = px - g.s[i].x * in.w, dy = (py - g.s[i].y * in.h) * 1.12f;
                best = fminf_(best, sqrtf_(dx * dx + dy * dy) - g.s[i].r * H);
            }
            constexpr float STEP = 6.0f, RINGS = 4;
            float ph = best < STEP * RINGS ? best / STEP : py / STEP;
            float w = sinf_(ph * TAU);
            u32 h = (u32)(x * 374761393 + y * 668265263); h = (h ^ (h >> 13)) * 1274126177u;
            int lum = (int)(w * 11) + (int)((h >> 24) & 7) - 3;
            row[x] = 0xFF000000u | (u32)iclamp(0xE6 + lum, 0, 255) << 16 | (u32)iclamp(0xDC + lum, 0, 255) << 8 | (u32)iclamp(0xC4 + lum, 0, 255);
        }
    }
    p.blitPixels(sand, in.x * k, in.y * k);
    for (int i = 0; i < g.n; ++i) {
        float R = g.s[i].r * H, x = in.x + g.s[i].x * in.w, y = in.y + g.s[i].y * H;
        p.fillCircle(x + R * 0.22f, y + R * 0.26f, R, rgba(0x3B3322, 70));
        u32 tone = i % 3 == 0 ? 0x6C7772 : i % 3 == 1 ? 0x89908A : 0x56615E;
        disc(p, x, y, R, mix(rgb(tone), rgb(0xFFFFFF), 60), mix(rgb(tone), rgb(0x10201A), 90));
        p.fillCircle(x - R * 0.3f, y - R * 0.38f, R * 0.34f, white(34));
        if (i % 2 == 0) p.fillCircle(x + R * 0.2f, y + R * 0.3f, R * 0.4f, rgba(0x6E8B52, 70));   // мох
    }
}

bool gardenClick(Rect r, int x, int y, void* st) {
    Garden& g = *(Garden*)st;
    Rect in = r.inset(20);
    if (!in.contains(x, y)) return false;
    float fx = (x - in.x) / (float)in.w, fy = (y - in.y) / (float)in.h;
    for (int i = 0; i < g.n; ++i) {
        float dx = (fx - g.s[i].x) * in.w, dy = (fy - g.s[i].y) * in.h, R = g.s[i].r * in.h;
        if (dx * dx + dy * dy > R * R) continue;
        g.s[i] = g.s[--g.n];
        return true;
    }
    if (g.n < MAX_STONES) { u64 h = wm::nowMs(); g.s[g.n++] = { fx, fy, 0.055f + (h % 9) * 0.009f }; }
    return true;
}

const ExtWidget GADGETS[] = {
    { { GD_GLASS_CLOCK, "Стеклянные часы", "clock", 210, 210 }, "Выпуклое стекло и секундная стрелка", 1000, true, 0, nullptr, nullptr, clockPaint, nullptr },
    { { GD_GAUGES, "Приборы", "activity", 250, 180 }, "Загрузка процессора и памяти стрелками", 100, true, sizeof(Gauges), nullptr, gaugesTick, gaugesPaint, gaugesClick },
    { { GD_SLIDES, "Слайды", "image", 270, 185 }, "Снимки из папки Картинки", 1000, true, sizeof(Slides), nullptr, slidesTick, slidesPaint, slidesClick },
    { { GD_BREATH, "Дыхание", "leaf", 210, 240 }, "Вдох, задержка, выдох", 50, true, 0, nullptr, nullptr, breathPaint, breathClick },
    { { GD_TEA, "Чай", "coffee", 200, 230 }, "Заварить и не забыть", 100, true, sizeof(Tea), nullptr, teaTick, teaPaint, teaClick },
    { { GD_GARDEN, "Сад камней", "mountain", 300, 200 }, "Щелчок кладёт камень или убирает", 0, true, sizeof(Garden), gardenInit, nullptr, gardenPaint, gardenClick },
    { { GD_TREE, "Ёлка", "snowflake", 220, 290 }, "Огни переключаются щелчком, внизу дни до Нового года", 60, true, sizeof(TreeState), nullptr, treeTick, treePaint, treeClick },
};
}

int gadgetCount() { return sizeof(GADGETS) / sizeof(GADGETS[0]); }
const ExtWidget* gadgetAt(int i) { return i >= 0 && i < gadgetCount() ? &GADGETS[i] : nullptr; }

namespace {
constexpr int INHALE_MS = 4000, HOLD_MS = 3000;
}
const char* breathWord(int ms) { return ms < INHALE_MS ? "Вдох" : ms < INHALE_MS + HOLD_MS ? "Пауза" : "Выдох"; }

void paintBreath(Painter& p, float cx, float cy, float r, int ms) {
    float open = ms < INHALE_MS ? smooth(ms / (float)INHALE_MS)
               : ms < INHALE_MS + HOLD_MS ? 1.0f
               : 1 - smooth((ms - INHALE_MS - HOLD_MS) / (float)(BREATH_MS - INHALE_MS - HOLD_MS));
    // Цветок из восьми кругов: на вдохе раскрывается и чуть поворачивается, на выдохе складывается.
    constexpr int PETALS = 8;
    float petal = r * (0.24f + 0.22f * open), off = r * 0.52f * open;
    for (int i = 0; i < PETALS; ++i) {
        float a = TAU * i / PETALS + open * 0.7f;
        float x = cx + cosf_(a) * off, y = cy + sinf_(a) * off;
        p.fillCircle(x, y, petal, i % 2 ? rgba(0x6FAF9C, 62) : rgba(0xE9C98A, 54));
        p.strokeCircle(x, y, petal, 1, white(70));
    }
    p.fillCircle(cx, cy, r * (0.16f + 0.05f * open), rgba(0xFFFDF4, 210));
}

void Ripples::drop(int x, int y) {
    if (n_ == MAX) { for (int i = 1; i < MAX; ++i) d_[i - 1] = d_[i]; --n_; }
    d_[n_++] = { x, y, wm::nowMs() };
}

Rect Ripples::tick() {
    Rect all;
    u64 now = wm::nowMs();
    int keep = 0;
    for (int i = 0; i < n_; ++i) {
        all = all.unite(box(d_[i]));
        if (now - d_[i].t0 < (u64)LIFE_MS) d_[keep++] = d_[i];
    }
    n_ = keep;
    return all;
}

// Настоящая рябь: обои под кольцом сдвигаются по наклону волны и подсвечиваются по её склону.
void Ripples::paint(Painter& p, const Window& desk) {
    const Surface* wall = wallpaperSurface();
    Surface& s = p.surface();
    if (!wall || !wall->px || wm::mixedDensity()) return;
    int k = p.pixelScale();
    u64 now = wm::nowMs();
    Rect clip = p.clipLocal();
    for (int i = 0; i < n_; ++i) {
        float t = (now - d_[i].t0) / (float)LIFE_MS;
        if (t >= 1) continue;
        float front = REACH * (1 - (1 - t) * (1 - t)), fade = (1 - t) * (1 - t);
        Rect b = box(d_[i]).intersect(clip);
        for (int y = b.y * k; y < b.bottom() * k; ++y) {
            if (y < 0 || y >= s.h) continue;
            for (int x = b.x * k; x < b.right() * k; ++x) {
                if (x < 0 || x >= s.w) continue;
                float dx = (float)x / k - d_[i].x, dy = (float)y / k - d_[i].y;
                float dist = sqrtf_(dx * dx + dy * dy), u = front - dist;
                constexpr float TRAIN = 54;          // длина хвоста волн за фронтом
                if (u < 0 || u > TRAIN || dist < 1) continue;
                float env = sinf_(u / TRAIN * PI) * fade, slope = cosf_(u * TAU / 18) * env;
                float push = slope * 5 * k / dist;
                int wx = iclamp(desk.frame.x * k + x + (int)(dx * push), 0, wall->w - 1);
                int wy = iclamp(desk.frame.y * k + y + (int)(dy * push), 0, wall->h - 1);
                u32 c = wall->row(wy)[wx];
                int light = (int)(slope * (dx + dy * 1.6f) / dist * -26);
                auto ch = [&](int sh) { return (u32)iclamp((int)((c >> sh) & 255) + light, 0, 255) << sh; };
                u32 a = (u32)(fminf_(1, env * 4) * 255), out = 0xFF000000u | ch(16) | ch(8) | ch(0);
                u32& dst = s.row(y)[x];
                dst = over(dst, premul((out & 0xFFFFFFu) | a << 24));
            }
        }
    }
}
}
