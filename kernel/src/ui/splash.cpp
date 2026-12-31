// ЫвакОС - заставка при загрузке (см. splash.hpp).
// Обожаю эту заставку.
// При загрузке у каждого режима своя сцена (bootscene.cpp), кадры рисует движок из
// cpu/bootanim.cpp. Знак Ывак Inc. с шестернёй остался на прощании и на экране ошибки.
#include "splash.hpp"
#include "../sched/sched.hpp"
#include "bootlogo.hpp"
#include "gfx.hpp"
#include "image.hpp"
#include "../framebuffer.hpp"
#include "../cpu/gearframe.hpp"
#include "../cpu/pit.hpp"
#include "../profile.hpp"
#include "../drivers/board.hpp"
#include "../lib/klog.hpp"
#include "../cpu/bootanim.hpp"
#include "bootscene.hpp"
#include "../desk/textvideo.hpp"

extern "C" const yvak::u8 yvak_boot_sign_start[], yvak_boot_sign_end[];
extern "C" const yvak::u8 yvak_boot_gear_start[], yvak_boot_gear_end[];
extern "C" const yvak::u8 yvak_boot_text_start[], yvak_boot_text_end[];
extern "C" const yvak::u8 yvak_boot_os_start[], yvak_boot_os_end[];

namespace yvak::ui::splash {
namespace {
// Своя палитра, не из темы: тема ещё не прочитана из профиля, а заставка
// должна выглядеть одинаково на любом железе.
constexpr Color NAVY = rgb(0x203C54);
constexpr Color RED = rgb(0xA7322B);
constexpr Color INK = rgb(0x161B26);

constexpr u64 FINISH_MS = 480;              // полоса доезжает до конца
constexpr int FRAME_MS = 16;
constexpr int FAREWELL_MS = 1000;
constexpr int FADE_FRAMES = 14;

bool g_built = false;
u32 g_turn = 0;
int g_percent = 0;
char g_stage[64];

Surface g_paper, g_gear, g_text;
gear::Scene g_scene;
int g_logoW = 0, g_logoX = 0, g_logoY = 0;
Rect g_slot;

Surface screen() {
    const fb::Framebuffer& f = fb::get();
    Surface s;
    s.px = reinterpret_cast<u32*>(f.base);
    s.w = (int)f.width; s.h = (int)f.height;
    s.stride = (int)(f.pitch / 4);
    s.owned = false;
    return s;
}

int logoPx(int v) { return v * g_logoW / logo::WIDTH; }

// Бумага из интро: сверху светлее, к краям чуть темнее, и мелкое зерно, иначе
// на плавном переходе в двенадцать оттенков видны полосы.
void paintPaper(Surface& s) {
    u32 seed = 0x2F6E2B1u;
    i64 hw = s.w / 2 + 1, hh = s.h / 2 + 1;
    for (int y = 0; y < s.h; ++y) {
        u32 r = 246 - 12 * (u32)y / (u32)s.h;
        u32 g = 242 - 15 * (u32)y / (u32)s.h;
        u32 b = 234 - 20 * (u32)y / (u32)s.h;
        u32* row = s.row(y);
        i64 dy = y - hh;
        i64 ky = dy * dy * 256 / (hh * hh);
        for (int x = 0; x < s.w; ++x) {
            i64 dx = x - hw;
            i64 d = dx * dx * 256 / (hw * hw) + ky;
            u32 shade = d > 80 ? (u32)((d - 80) / 32) : 0;   // до 13 единиц к углам
            seed = seed * 1664525u + 1013904223u;
            u32 noise = (seed >> 30) & 3;
            row[x] = 0xFF000000u | ((r - shade + noise) << 16) | ((g - shade + noise) << 8) | (b - shade + noise);
        }
    }
}

bool textBoot() { return profile::info().shell == profile::SHELL_TEXT; }

// Ровная заливка с вертикальным переходом: основа для фонов сборок.
void paintGradient(Surface& s, u32 top, u32 bottom) {
    for (int y = 0; y < s.h; ++y) {
        u32 c = mix(rgb(top), rgb(bottom), (u32)(255 * y / (s.h > 1 ? s.h - 1 : 1))) | 0xFF000000u;
        u32* row = s.row(y);
        for (int x = 0; x < s.w; ++x) row[x] = c;
    }
}

// У каждой сборки своя заставка: фон и подпись. Знак Ывак Inc. и шестерня общие,
// это одна система. Фоны светлые: тёмно-синий знак должен читаться на любом.
void paintBackground(Surface& s) {
    Painter p(s);
    int w = s.w, h = s.h;
    switch (profile::id()) {
    case profile::YVAK95: {
        // Коридор НИИ: побелка, внизу масляная зелёная краска и красная отбивка.
        int paint = h * 4 / 5;
        p.fill(Rect(0, 0, w, paint), rgb(0xE8E4D6));
        for (int y = 0; y < paint; y += 3) p.hline(0, y, w, rgba(0x9A9481, (y / 3) % 7 == 0 ? 22 : 8));
        p.fill(Rect(0, paint, w, h - paint), rgb(0x5E7F68));
        p.fill(Rect(0, paint - 6, w, 6), rgb(0x8E2A1E));
        break;
    }
    case profile::LEGKAYA:
        // Без зерна и виньетки: на слабой машине даже заставка не тратит лишнего.
        paintGradient(s, 0xF2F2F0, 0xE2E6EC);
        break;
    case profile::MOSTECH:
        paintGradient(s, 0xF4F1E6, 0xE6EDE4);
        // Внизу полочка школьной доски, подпись остаётся на светлом.
        p.fill(Rect(0, h - h / 18, w, h / 18), rgb(0x23382D));
        p.fill(Rect(0, h - h / 18, w, 8), rgb(0x7A5232));
        break;
    case profile::KRUZHOK:
        paintGradient(s, 0xFBF7EE, 0xF4EFE2);
        for (int x = 0; x < w; x += 24) p.vline(x, 0, h, rgba(0x3D6FE0, (x / 24) % 5 == 0 ? 50 : 20));
        for (int y = 0; y < h; y += 24) p.hline(0, y, w, rgba(0x3D6FE0, (y / 24) % 5 == 0 ? 50 : 20));
        break;
    case profile::TABLO: {
        // Пустые пластинки табло: светлые, чтобы знак читался.
        paintGradient(s, 0xEFEFEA, 0xDADCDC);
        int cw = w / 40, ch = cw * 8 / 5;
        for (int y = ch / 4; y < h; y += ch + ch / 5)
            for (int x = cw / 8; x < w; x += cw + cw / 10) {
                Rect c(x, y, cw, ch);
                p.fillRound(c, (float)cw / 8, rgba(0x24282D, 12));
                p.fill(Rect(x, y + ch / 2 - 1, cw, 2), rgba(0x24282D, 34));
            }
        break;
    }
    case profile::RADIO:
        paintGradient(s, 0xF6E7C8, 0xE9CFA0);
        for (int i = 1; i < 12; ++i) p.strokeCircle(w * 0.5f, h * 1.1f, (float)(h * i / 10), 3, rgba(0xA7322B, 40));
        break;
    case profile::RAZUM:
        paintGradient(s, 0xEEF3FA, 0xDCE6F4);
        for (int x = 0; x < w; x += 48) p.vline(x, 0, h, rgba(0x203C54, 14));
        for (int y = 0; y < h; y += 48) p.hline(0, y, w, rgba(0x203C54, 14));
        break;
    default:
        paintPaper(s);
        break;
    }
}

bool decode(const u8* start, const u8* end, Surface& out) {
    return decodeImage(start, (u64)(end - start), out);
}

bool scaled(const u8* start, const u8* end, int w, int h, Surface& out) {
    Surface src;
    if (!decode(start, end, src)) return false;
    bool ok = out.alloc(w, h);
    if (ok) scaleInto(src, out, false);
    src.release();
    return ok;
}

void drop() {
    g_paper.release();
    g_gear.release();
    g_text.release();
    g_built = false;
}

void copyPaper(Surface& s, Rect r) {
    for (int y = r.y; y < r.bottom(); ++y) {
        u32* dst = s.row(y);
        const u32* src = g_paper.row(y);
        for (int x = r.x; x < r.right(); ++x) dst[x] = src[x];
    }
}

void present(Rect r) { fb::presentRect((u64)r.x, (u64)r.y, (u64)r.w, (u64)r.h); }

void paintFooter(Surface& s);

// Подпись внизу: у полной системы логотип ЫвакОС, у сборок имя и девиз сборки.
void paintCaption(Surface& s) {
    if (profile::is(profile::FULL)) { paintFooter(s); return; }
    const profile::Info& in = profile::info();
    Painter p(s);
    int k = fb::uiScale();
    bool onDark = profile::is(profile::YVAK95);
    Color c = onDark ? rgb(0xF4F1E6) : NAVY;
    int y = s.h - s.h / 10;
    p.textIn(Rect(0, y - 30 * k, s.w, 40 * k), in.name, font(30 * k, 800), c, AL_CENTER | AL_VCENTER);
    p.textIn(Rect(0, y + 12 * k, s.w, 26 * k), in.motto, font(16 * k, 500), onDark ? rgb(0xD8D4C4) : RED, AL_CENTER | AL_VCENTER);
}

// Логотип ЫвакОС внизу экрана: загружается всё-таки она, а не контора.
void paintFooter(Surface& s) {
    Surface mark;
    if (!decode(yvak_boot_os_start, yvak_boot_os_end, mark)) return;
    int w = s.w / 9 < 160 ? 160 : s.w / 9;
    int h = mark.h * w / mark.w;
    Surface small;
    if (small.alloc(w, h)) {
        scaleInto(mark, small, false);
        Painter p(s);
        p.blit(small, (s.w - w) / 2, s.h - h - s.h / 14);
        small.release();
    }
    mark.release();
}

bool build() {
    Surface s = screen();
    if (!s.px || s.w < 320 || s.h < 240) return false;
    drop();
    gear::init();
    g_logoW = s.w * 2 / 5 < s.h * 3 / 5 ? s.w * 2 / 5 : s.h * 3 / 5;
    int logoH = logoPx(logo::HEIGHT);
    g_logoX = (s.w - g_logoW) / 2;
    g_logoY = (s.h - logoH) / 2 - s.h / 16;

    Surface sign;
    bool ok = g_paper.alloc(s.w, s.h)
        && scaled(yvak_boot_sign_start, yvak_boot_sign_end, g_logoW, logoH, sign)
        && scaled(yvak_boot_gear_start, yvak_boot_gear_end, g_logoW, logoH, g_gear)
        && scaled(yvak_boot_text_start, yvak_boot_text_end, logoPx(logo::TEXT_W), logoPx(logo::TEXT_H), g_text);
    if (!ok) { sign.release(); drop(); return false; }

    paintBackground(g_paper);
    copyPaper(s, s.rect());
    {
        Painter p(s);
        p.blit(sign, g_logoX, g_logoY);
    }
    sign.release();
    paintCaption(s);

    g_slot = Rect(g_logoX + logoPx(logo::TEXT_X), g_logoY + logoPx(logo::TEXT_Y),
                  logoPx(logo::TEXT_W), logoPx(logo::TEXT_H));

    int radius = logoPx(logo::GEAR_RADIUS);
    gear::Scene sc;
    sc.gear = g_gear.px; sc.gearW = g_gear.w; sc.gearH = g_gear.h; sc.gearStride = g_gear.stride;
    sc.originX = g_logoX; sc.originY = g_logoY;
    // Масштаб считаем в 64 битах: ось задана в 1/256 пикселя, а 16.16 от 180349 в int не лезет.
    sc.centreX = (int)(((i64)logo::GEAR_CX << 8) * g_logoW / logo::WIDTH);
    sc.centreY = (int)(((i64)logo::GEAR_CY << 8) * g_logoW / logo::WIDTH);
    sc.radius = radius;
    sc.under = g_paper.px; sc.underStride = g_paper.stride;
    sc.dst = s.px; sc.dstStride = s.stride;
    sc.x0 = g_logoX + logoPx(logo::GEAR_CLIP) + 1;
    sc.x1 = g_logoX + (sc.centreX >> 16) + radius + 2;
    sc.y0 = g_logoY + (sc.centreY >> 16) - radius - 2;
    sc.y1 = g_logoY + (sc.centreY >> 16) + radius + 3;
    g_scene = sc;
    gear::draw(g_scene, g_turn);
    g_built = true;
    fb::markDirtyAll();
    fb::present();
    return true;
}

// Таймер может и не идти: завершение работы прерывания не запрещает, а вот паника запрещает.
bool timerAlive() {
    u64 flags;
    asm volatile("pushfq; pop %0" : "=r"(flags));
    return (flags & 0x200) != 0;
}

void waitUntil(u64 when) {
    if (!timerAlive()) return;
    while (pit::ticks() < when) asm volatile("hlt");
}

// Кубика Эрмита: начинает с заданной скорости, приходит точно в цель со скоростью ноль.
float hermite(float u, float distance, float startSpeed) {
    float u2 = u * u, u3 = u2 * u;
    return distance * (3 * u2 - 2 * u3) + startSpeed * (u - 2 * u2 + u3);
}

void paintText(Surface& s, float grow, u32 alpha) {
    int w = (int)((float)g_text.w * grow), h = (int)((float)g_text.h * grow);
    if (w < 2 || h < 2) return;
    Surface piece;
    if (!piece.alloc(w, h)) return;
    scaleInto(g_text, piece, false);
    int ox = g_slot.x + (g_slot.w - w) / 2, oy = g_slot.y + (g_slot.h - h) / 2;
    for (int y = 0; y < h; ++y) {
        int sy = oy + y;
        if (sy < 0 || sy >= s.h) continue;
        const u32* src = piece.row(y);
        u32* dst = s.row(sy);
        for (int x = 0; x < w; ++x) {
            int sx = ox + x;
            if (sx < 0 || sx >= s.w) continue;
            // Цвет в картинке уже умножен на альфу, поэтому обычный mix тут затемнил бы края.
            u32 c = src[x], d = dst[sx];
            u32 keep = 255 - (c >> 24) * alpha / 255;
            u32 r = ((c >> 16) & 255) * alpha / 255 + ((d >> 16) & 255) * keep / 255;
            u32 g = ((c >> 8) & 255) * alpha / 255 + ((d >> 8) & 255) * keep / 255;
            u32 b = (c & 255) * alpha / 255 + (d & 255) * keep / 255;
            dst[sx] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
    piece.release();
}

}

void paintLogo(Surface& s, int x, int y, int width) {
    int h = width * logo::HEIGHT / logo::WIDTH;
    Surface sign, gearImg;
    if (!scaled(yvak_boot_sign_start, yvak_boot_sign_end, width, h, sign)) return;
    if (scaled(yvak_boot_gear_start, yvak_boot_gear_end, width, h, gearImg)) {
        // Шестерня в покое: только половина правее черты, как в рисунке.
        int clip = logo::GEAR_CLIP * width / logo::WIDTH + 1;
        Painter p(s);
        p.blitPart(gearImg, Rect(clip, 0, width - clip, h), x + clip, y);
        gearImg.release();
    }
    Painter p(s);
    p.blit(sign, x, y);
    sign.release();
    Surface word;
    if (scaled(yvak_boot_text_start, yvak_boot_text_end, logo::TEXT_W * width / logo::WIDTH, logo::TEXT_H * width / logo::WIDTH, word)) {
        p.blit(word, x + logo::TEXT_X * width / logo::WIDTH, y + logo::TEXT_Y * width / logo::WIDTH);
        word.release();
    }
}

namespace {
// Какая сцена на экране. До меню режим ещё не выбран, но доску узнаём по плате.
bool g_chosen = false;
bool g_threads = false;        // планировщик запущен: кадры рисует поток, а не таймер
bool g_running = false;
Surface g_drawnOn;
profile::Id g_drawnId = profile::COUNT;

profile::Id look() {
    if (!g_chosen && profile::is(profile::FULL) && board::mostech()) return profile::MOSTECH;
    return profile::id();
}

void run(bool on) {
    if (on == g_running) return;
    if (on) bootanim::start(); else bootanim::stop();
    g_running = on;
}

// Экран и режим те же - достаточно показать кадр заново, фон на 4K рисуется не мгновенно.
bool ensureScene() {
    Surface s = screen();
    if (!s.px || s.w < 320 || s.h < 240) return false;
    profile::Id id = look();
    if (bootanim::active() && g_drawnOn.px == s.px && g_drawnOn.w == s.w && g_drawnOn.h == s.h && g_drawnId == id) {
        bootanim::refresh({ 0, 0, s.w, s.h });
        return true;
    }
    u64 t0 = pit::ticks();
    bool ok = bootscene::build(id, s, bootanim::active());
    g_drawnOn = s;
    g_drawnId = id;
    klog::f("заставка: %s, %dx%d, фон за %d мс\n", profile::info(id).key, s.w, s.h, (int)(pit::ticks() - t0));
    if (ok && g_stage[0]) bootscene::stage(g_stage, g_percent);
    return ok;
}

// splash=slow в строке загрузчика: постоять на каждой стадии, чтобы рассмотреть сцену.
constexpr u64 SLOW_MS = 700;
bool g_slow = false;
void linger() {
    if (g_slow && g_running) waitUntil(pit::ticks() + SLOW_MS);
}

void remember(const char* stage, int percent) {
    int i = 0;
    for (; stage && stage[i] && i < 63; ++i) g_stage[i] = stage[i];
    g_stage[i] = 0;
    g_percent = percent < 0 ? 0 : (percent > 100 ? 100 : percent);
}
}

void show(const char* text, int percent) {
    if (!fb::ready()) return;
    if (textBoot()) { yvak::desk::tvideo::bootStage(text, percent); return; }
    if (!fontsInit()) return;
    if (!bootanim::active() && !ensureScene()) return;
    remember(text, percent);
    bootscene::stage(g_stage, g_percent);
    run(true);
    linger();
}

void pause() { run(false); }

void repaint() {
    g_chosen = true;
    if (textBoot() || !fb::ready() || !fontsInit()) return;
    run(false);
    if (ensureScene()) run(!g_threads);
}

void handOver() {
    run(false);
    g_threads = true;
}

void stage(const char* text, int percent) {
    if (textBoot()) {
        // Режим выбрали в меню уже после картинки: она больше не нужна.
        if (bootanim::active()) { run(false); bootscene::release(); }
        yvak::desk::tvideo::bootStage(text, percent);
        return;
    }
    if (!bootanim::active()) return;
    remember(text, percent);
    bootscene::stage(g_stage, g_percent);
    linger();
}

void slowDown() { g_slow = true; }

void step(unsigned ms) { if (!g_running) bootanim::frame((int)ms); }

void finish() {
    if (!bootanim::active()) return;
    run(false);
    bootanim::percent(100);
    // Полоса доходит до конца, и сразу дальше: ради красоты никто ждать не должен.
    u64 start = pit::ticks(), last = start;
    while (timerAlive() && last - start < FINISH_MS) {
        waitUntil(last + FRAME_MS);
        u64 now = pit::ticks();
        bootanim::frame((int)(now - last));
        last = now;
    }
    bootscene::release();
    g_drawnId = profile::COUNT;
}

// Питание не отключилось: система уже всё записала, дальше человек сам.
void stayedOn() {
    if (textBoot() || !fb::ready() || !fontsInit()) return;
    Surface s = screen();
    const int k = fb::uiScale();
    {
        Painter p(s);
        p.fill(s.rect(), INK);
        p.textIn(Rect(0, s.h / 2 - 50 * k, s.w, 40 * k), "Всё сохранено, но питание не отключилось", font(28 * k, 700), rgb(0xFFFFFF), AL_CENTER | AL_VCENTER);
        p.textIn(Rect(0, s.h / 2, s.w, 30 * k), "Подержите кнопку питания пять секунд", font(18 * k, 400), rgb(0xC8CCD6), AL_CENTER | AL_VCENTER);
    }
    fb::markDirtyAll();
    fb::present();
}

void farewell(const char* title, const volatile bool* savingDone) {
    if (textBoot()) { yvak::desk::tvideo::bootFarewell(title, savingDone); return; }
    if (!fb::ready() || !fontsInit()) return;
    fb::beginSharedScreen();
    g_turn = 0;
    if (!build()) return;
    Surface s = screen();
    paintText(s, 1.0f, 255);
    {
        Painter p(s);
        int k = fb::uiScale();
        p.textIn(Rect(0, g_logoY + logoPx(logo::HEIGHT) + 12 * k, s.w, 56 * k), title, font(40 * k, 800), NAVY, AL_CENTER | AL_VCENTER);
    }
    fb::markDirtyAll();
    fb::present();

    Rect r(g_scene.x0, g_scene.y0, g_scene.x1 - g_scene.x0, g_scene.y1 - g_scene.y0);
    bool alive = timerAlive();

    // Шестерня крутится ровно столько, сколько идёт запись на диск. Спать тут можно
    // только через nap: через hlt поток держал бы квант, отнимая его у самой записи.
    u32 from = 0;
    float speed = 0;
    if (alive && savingDone && !*savingDone) {
        u64 t0 = pit::ticks();
        while (!*savingDone) {
            from = (u32)((pit::ticks() - t0) * gear::TURN_PER_MS);
            gear::draw(g_scene, from);
            present(r);
            sched::nap(FRAME_MS);
        }
        speed = (float)(gear::TURN_PER_MS * FAREWELL_MS);
    }
    u32 phase = from & (gear::TURN - 1);
    float distance = (float)(gear::TURN - phase);

    u64 start = pit::ticks();
    while (alive) {
        int ms = (int)(pit::ticks() - start);
        if (ms >= FAREWELL_MS) break;
        float u = (float)ms / (float)FAREWELL_MS;
        gear::draw(g_scene, phase + (u32)hermite(u, distance, speed));
        present(r);
        waitUntil(pit::ticks() + FRAME_MS);
    }
    gear::draw(g_scene, 0);

    for (int i = 0; i < FADE_FRAMES; ++i) {
        Painter p(s);
        p.fill(s.rect(), rgba(0x161B26, 44));
        fb::markDirtyAll();
        fb::present();
        waitUntil(pit::ticks() + FRAME_MS);
    }
    Painter p(s);
    p.fill(s.rect(), INK);
    fb::markDirtyAll();
    fb::present();
    drop();
}
}
