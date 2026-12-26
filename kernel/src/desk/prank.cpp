// ЫвакОС - вирус ЫВАК-667, безвредный. Старый ЫВАК-666 (apps/virus.cpp) портит кадр мимо
// wm и вешает машину, для проверки он не годится: после него только кнопка сброса.
// Этот играет через wm: трясёт и роняет окна, панель, Пуск и виджеты, подменяет
// заголовки, мигает ночным светом и курсорами, а в конце всё ставит на место.
//
// Рамки окон он не трогает вообще, только сдвиг анимации (animDx/animDy), прозрачность и
// заголовок. Указатели на окна между тиками не разыменовываю: каждый тик иду по живому
// списку wm и ищу окно у себя по адресу, так закрытое посреди шутки окно ничего не ломает.
// Esc в любой момент - сразу всё вернуть.
#include "desk.hpp"
#include "../audio/audio.hpp"
#include "../drivers/keyboard.hpp"
#include "../framebuffer.hpp"
#include "../lib/string.h"
#include "../ui/text.hpp"
#include "../ui/wm.hpp"

namespace yvak::desk {
namespace {
using namespace yvak::ui;

constexpr int MAX_VICTIMS = 96, TICK_MS = 40;
// Фазы в мс от начала: заражение, тряска, падение, возврат, конец.
constexpr u64 T_SHAKE = 3000, T_FALL = 9000, T_BACK = 14000, T_END = 17500;
constexpr u64 BACK_MS = 1800;
const char* const INFECTED = "ЗАРАЖЕНО ЫВАК-667";
const char* const MATRIX = "01YVAK667#$%&*+=<>";

void copyTitle(char* dst, const char* src, int cap) {
    int i = 0;
    for (; src[i] && i < cap - 1; ++i) dst[i] = src[i];
    dst[i] = 0;
}

struct Victim {
    Window* w = nullptr;
    char title[96];
    bool renamed = false;
    int dy = 0, vy = 0;       // падение: сдвиг и скорость в точках
    int fromDx = 0, fromDy = 0;
    u8 seed = 0;
};

class Prank : public Window {
public:
    Prank() : Window("ЫВАК-667", wm::screenW(), wm::screenH(), WF_TOPMOST | WF_NOSHADOW | WF_NOTASKBAR | WF_TRANSPARENT) {
        radius = 0;
        t0_ = wm::nowMs();
        seed_ = (u32)t0_ | 1;
        for (int i = 0; i < COLS; ++i) drop_[i] = (int)(rnd() % 40) - 40;
        audio::play(audio::SND_WARN);
        setTimer(TICK_MS);
    }
    ~Prank() override { restoreAll(); }

    Color background() const override { return rgba(0, 0); }

    bool onKey(const KeyEvent& e) override {
        if (e.down && e.key == keyboard::K_ESC) { finish(); return true; }
        return true;
    }
    bool onCloseRequest() override { restoreAll(); return true; }

    void onTimer() override {
        u64 t = wm::nowMs() - t0_;
        if (t >= T_END) { finish(); return; }
        collect();
        if (t < T_BACK) attack(t);
        else comeBack(t);
        for (int i = 0; i < COLS; ++i) if ((drop_[i] += 1 + (int)(rnd() % 2)) > 60) drop_[i] = -(int)(rnd() % 20);
        if (t >= T_FALL && t < T_BACK && t / 1000 != lastBeep_) { lastBeep_ = t / 1000; audio::play(audio::SND_ERROR); }
        invalidate();
        wm::damageAll();
    }

    void paint(Painter& p) override {
        u64 t = wm::nowMs() - t0_;
        Rect r(0, 0, clientW(), clientH());
        paintRain(p, r, t);
        if (t >= T_SHAKE && t < T_BACK) paintGlitch(p, r, t);
        if (t >= T_FALL && t < T_BACK) {
            paintSkull(p, r.w / 2, r.h / 2 - 140, 9);
            banner(p, r, r.h / 2 + 40, "СИСТЕМА ВЗЛОМАНА", rgb(0xFF2A2A), 56);
        } else if (t < T_SHAKE) {
            banner(p, r, r.h / 2, (t / 300) % 2 ? "ЗАРАЖЕНИЕ..." : "ЗАРАЖЕНИЕ", rgb(0x33FF55), 48);
        } else if (t >= T_BACK) {
            banner(p, r, r.h / 2 - 30, "Шутка! ЫВАК-667 ничего не сломал.", rgb(0xF2E6C8), 40);
            banner(p, r, r.h / 2 + 30, "Окна, панель и настройки на месте.", rgb(0xC8BCA0), 22);
        }
    }

private:
    static constexpr int COLS = 64;
    Victim v_[MAX_VICTIMS];
    int n_ = 0;
    int drop_[COLS];
    u64 t0_ = 0, lastBeep_ = ~0ull, nextNight_ = 0;
    u32 seed_;
    bool restored_ = false, closing_ = false;

    u32 rnd() { seed_ = seed_ * 1103515245u + 12345u; return seed_ >> 8; }

    bool mine(const Window* w) const { return w == this || (w->flags & WF_ABOVEALL); }
    Victim* find(const Window* w) {
        for (int i = 0; i < n_; ++i) if (v_[i].w == w) return &v_[i];
        return nullptr;
    }

    // Новые окна, открытые посреди шутки, тоже идут в дело.
    void collect() {
        for (int i = 0; i < wm::count() && n_ < MAX_VICTIMS; ++i) {
            Window* w = wm::at(i);
            if (!w || w->dead || mine(w) || find(w)) continue;
            Victim& v = v_[n_++];
            v = Victim{};
            v.w = w;
            copyTitle(v.title, w->title, (int)sizeof(v.title));
            v.seed = (u8)rnd();
        }
    }

    template <typename F> void forLive(F fn) {
        for (int i = 0; i < wm::count(); ++i) {
            Window* w = wm::at(i);
            if (!w || w->dead || mine(w)) continue;
            if (Victim* v = find(w)) fn(*w, *v);
        }
    }

    void attack(u64 t) {
        bool falling = t >= T_FALL;
        int amp = t < T_SHAKE ? 0 : (int)((t - T_SHAKE) * 14 / (T_FALL - T_SHAKE)) + 2;
        int floor = wm::screenH();
        forLive([&](Window& w, Victim& v) {
            if (w.animKind) return;  // своя анимация окна важнее
            if (t >= T_SHAKE && !v.renamed && (w.flags & WF_DECOR)) {
                copyTitle(w.title, INFECTED, (int)sizeof(w.title));
                v.renamed = true;
            }
            if (!amp) return;
            int jx = (int)(rnd() % (u32)(amp * 2 + 1)) - amp;
            int jy = (int)(rnd() % (u32)(amp * 2 + 1)) - amp;
            if (falling) fall(w, v, floor);
            w.animDx = jx;
            w.animDy = v.dy + (falling ? 0 : jy);
            w.opacity = (rnd() % 9 == 0) ? 150 + rnd() % 100 : 255;
        });
        if (t >= T_SHAKE) {
            wm::setCursorOverride((int)((t / 150) % CUR_COUNT));
            if (wm::nowMs() >= nextNight_) {
                nextNight_ = wm::nowMs() + 250 + rnd() % 400;
                fb::setColorFilter((int)(rnd() % 101), (int)(rnd() % 40));
            }
        }
    }

    // Падение с отскоком: окно не уходит ниже края экрана больше чем на две трети.
    void fall(const Window& w, Victim& v, int floor) {
        int limit = floor - w.frame.y - w.frame.h / 3;
        if (limit < 0) limit = 0;
        v.vy += 3 + v.seed % 3;
        v.dy += v.vy;
        if (v.dy > limit) { v.dy = limit; v.vy = -v.vy * 2 / 5; }
    }

    void comeBack(u64 t) {
        if (!restored_) undoGlobal();
        u64 k = t - T_BACK;
        int left = k >= BACK_MS ? 0 : (int)(256 - k * 256 / BACK_MS);
        forLive([&](Window& w, Victim& v) {
            if (w.animKind) return;
            if (!v.fromDx && !v.fromDy && (w.animDx || w.animDy)) { v.fromDx = w.animDx; v.fromDy = w.animDy; }
            w.animDx = v.fromDx * left / 256;
            w.animDy = v.fromDy * left / 256;
            w.opacity = 255;
            untitle(w, v);
        });
    }

    void untitle(Window& w, Victim& v) {
        if (!v.renamed) return;
        if (strcmp(w.title, INFECTED) == 0) copyTitle(w.title, v.title, (int)sizeof(w.title));
        v.renamed = false;
    }

    // Ночной свет и курсор: то, что не принадлежит окнам.
    void undoGlobal() {
        restored_ = true;
        wm::setCursorOverride(-1);
        applyDisplayPrefs();
    }

    void restoreAll() {
        undoGlobal();
        forLive([&](Window& w, Victim& v) {
            if (!w.animKind) { w.animDx = 0; w.animDy = 0; }
            w.opacity = 255;
            untitle(w, v);
        });
        n_ = 0;
        wm::damageAll();
    }

    void finish() {
        if (closing_) return;
        closing_ = true;
        restoreAll();
        close();
    }

    void paintRain(Painter& p, Rect r, u64 t) {
        const Face* f = font(18, BOLD, MONO);
        int step = r.w / COLS, lineH = 22;
        u32 fade = t < 800 ? (u32)(t * 255 / 800) : t >= T_BACK ? (u32)(T_END - t) * 255 / (T_END - T_BACK) : 255;
        p.fill(r, rgba(0x000000, fade * 70 / 255));
        int glyphs = (int)strlen(MATRIX);
        for (int c = 0; c < COLS; ++c) {
            for (int k = 0; k < 14; ++k) {
                int row = drop_[c] - k;
                if (row < 0 || row * lineH > r.h) continue;
                char s[4] = { MATRIX[(c * 7 + row * 3 + (int)(t / 120)) % glyphs], 0 };
                u32 a = (u32)(255 - k * 17) * fade / 255;
                p.text(r.x + c * step, row * lineH, s, f, rgba(k ? 0x33FF66 : 0xD8FFD8, a));
            }
        }
    }

    void paintGlitch(Painter& p, Rect r, u64 t) {
        int count = 6 + (int)((t - T_SHAKE) / 600);
        for (int i = 0; i < count; ++i) {
            int w = 40 + (int)(rnd() % 400), h = 4 + (int)(rnd() % 30);
            Rect b((int)(rnd() % (u32)r.w), (int)(rnd() % (u32)r.h), w, h);
            static const u32 TINT[] = { 0xFF2040, 0x20FF60, 0x3060FF, 0xFFFFFF, 0x000000 };
            p.fill(b, rgba(TINT[rnd() % 5], 90 + rnd() % 120));
        }
    }

    void paintSkull(Painter& p, int cx, int cy, int k) {
        Color bone = rgba(0xE8E0CC, 235), hole = rgba(0x120808, 255);
        p.fillCircle((float)cx, (float)cy, (float)(k * 11), bone);
        p.fillRound(Rect(cx - k * 7, cy + k * 5, k * 14, k * 8), (float)k * 2, bone);
        p.fillCircle((float)(cx - k * 4), (float)cy, (float)(k * 3), hole);
        p.fillCircle((float)(cx + k * 4), (float)cy, (float)(k * 3), hole);
        float nose[6] = { (float)cx, (float)(cy + k * 3), (float)(cx - k * 2), (float)(cy + k * 6), (float)(cx + k * 2), (float)(cy + k * 6) };
        p.polygon(nose, 3, hole);
        for (int i = -2; i <= 2; ++i) p.fill(Rect(cx + i * k * 2 - k / 2, cy + k * 9, k, k * 4), hole);
    }

    void banner(Painter& p, Rect r, int y, const char* s, Color c, int size) {
        const Face* f = font(size, BOLD);
        int w = textWidth(f, s), jx = (int)(rnd() % 7) - 3;
        p.text(r.x + (r.w - w) / 2 + jx + 3, y + 3, s, f, rgba(0x000000, 200));
        p.text(r.x + (r.w - w) / 2 + jx, y, s, f, c);
    }
};

Prank* g_prank = nullptr;
}

bool startPrank() {
    for (int i = 0; i < wm::count(); ++i) if (wm::at(i) == g_prank && !g_prank->dead) return false;
    g_prank = new Prank();
    wm::add(g_prank, true);
    return true;
}
}
