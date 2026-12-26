// ЫвакОС - перелистывание окон по Win+Tab. У Aurora окна встают стопкой в перспективе,
// у остальных спокойная лента. Открывается из настоящих мест окон и туда же возвращается.
#include "edition.hpp"
#include "../drivers/keyboard.hpp"
#include "../ui/image.hpp"

namespace yvak::desk {
bool windowThumb(const Window* w, Surface& out, int maxW, int maxH) {
    if (!w->surf.px || w->frame.w <= 0 || w->frame.h <= 0) return false;
    int tw = w->frame.w, th = w->frame.h;
    if (tw > maxW) { th = th * maxW / tw; tw = maxW; }
    if (th > maxH) { tw = tw * maxH / th; th = maxH; }
    if (!out.alloc(imax(1, tw), imax(1, th))) return false;
    scaleInto(w->surf, out, false);
    return true;
}

namespace {
constexpr int MAX_CARDS = 10, MOVE_MS = 260, OPEN_MS = 320, TICK_MS = 12;
constexpr float FOCAL = 1400;

// Где стоит карточка: центр, глубина, поворот вокруг вертикали и видимость.
struct Pose { float x, y, z, turn, alpha; };

Pose blend(const Pose& a, const Pose& b, float t) {
    auto m = [t](float p, float q) { return p + (q - p) * t; };
    return { m(a.x, b.x), m(a.y, b.y), m(a.z, b.z), m(a.turn, b.turn), m(a.alpha, b.alpha) };
}
float ease(float t) { t = fclamp(t, 0, 1); return 1 - (1 - t) * (1 - t) * (1 - t); }

u32 lerpPx(u32 a, u32 b, u32 t) {
    u32 rb = (a & 0xFF00FF) + (((b & 0xFF00FF) - (a & 0xFF00FF)) * t >> 8), ag = ((a >> 8) & 0xFF00FF) + ((((b >> 8) & 0xFF00FF) - ((a >> 8) & 0xFF00FF)) * t >> 8);
    return (rb & 0xFF00FF) | (ag & 0xFF00FF) << 8;
}
u32 scaleAll(u32 c, u32 t) { return lerpPx(0, c, t); }

// Карточка в перспективе. Поворот только вокруг вертикали, поэтому каждый столбец экрана
// попадает ровно в один столбец картинки, и глубина считается раз на столбец.
void drawCard(Surface& s, const Surface& tex, const Pose& q, float hw, float hh, float cx, float cy) {
    float c = cosf_(q.turn), sn = sinf_(q.turn);
    int k = s.scale;
    auto screenX = [&](float u) { return cx + (q.x + u * c) * FOCAL / (FOCAL + q.z + u * sn); };
    int x0 = imax(0, ifloor(screenX(-hw) * k)), x1 = imin(s.w, iceil(screenX(hw) * k));
    u32 al = (u32)(fclamp(q.alpha, 0, 1) * 256);
    if (!al) return;
    for (int x = x0; x < x1; ++x) {
        float sx = (x + 0.5f) / k - cx, den = FOCAL * c - sx * sn;
        if (den < 1) continue;
        float u = (sx * (FOCAL + q.z) - FOCAL * q.x) / den;
        if (u < -hw || u > hw) continue;
        float scale = FOCAL / (FOCAL + q.z + u * sn);
        float top = (cy + (q.y - hh) * scale) * k, bot = (cy + (q.y + hh) * scale) * k;
        float tx = fclamp((u + hw) / (2 * hw) * tex.w - 0.5f, 0, tex.w - 1.001f);
        int ix = (int)tx; u32 fx = (u32)((tx - ix) * 256);
        int ix1 = imin(ix + 1, tex.w - 1);
        float step = tex.h / (bot - top);
        // Дальний край чуть темнее: свет падает на переднюю кромку стопки.
        u32 shade = 256 - (u32)fclamp(q.z * 0.045f, 0, 70);
        for (int y = imax(0, ifloor(top)); y < imin(s.h, iceil(bot)); ++y) {
            float cover = fminf_(1, fminf_(y + 1 - top, bot - y));
            if (cover <= 0) continue;
            float ty = fclamp((y + 0.5f - top) * step - 0.5f, 0, tex.h - 1.001f);
            int iy = (int)ty; u32 fy = (u32)((ty - iy) * 256);
            const u32 *a = tex.row(iy), *b = tex.row(imin(iy + 1, tex.h - 1));
            u32 px = lerpPx(lerpPx(a[ix], a[ix1], fx), lerpPx(b[ix], b[ix1], fx), fy);
            u32 alpha = px >> 24;
            px = scaleAll(px, shade);
            px = (px & 0xFFFFFF) | alpha << 24;
            px = scaleAll(px, (u32)(al * cover));
            u32& d = s.row(y)[x];
            d = over(d, px);
        }
    }
}

class Flip : public Window {
public:
    int n = 0;
    Flip() : Window("", 100, 100, WF_POPUP | WF_TOPMOST | WF_NOFOCUS | WF_NOTASKBAR | WF_NOSHADOW) {
        frame = wm::outputArea(wm::primaryArea().x + 1, wm::primaryArea().y + 1);
        radius = 0; solidBg = true; fadeMs = -1;
        Window* list[64];
        int m = 0;
        for (int i = 0; i < wm::count() && m < 64; ++i) {
            Window* w = wm::at(i);
            if (w->dead || (w->flags & (WF_NOTASKBAR | WF_POPUP | WF_SHELL)) || !wm::onWorkspace(w)) continue;
            int j = m++;
            for (; j > 0 && list[j - 1]->lastFocusTick < w->lastFocusTick; --j) list[j] = list[j - 1];
            list[j] = w;
        }
        for (int i = 0; i < m && n < MAX_CARDS; ++i) {
            Card& c = card_[n];
            if (!windowThumb(list[i], c.tex, frame.w * 6 / 10, frame.h * 6 / 10)) continue;
            c.win = list[i]; ++n;
        }
        t0_ = wm::nowMs();
        setTimer(TICK_MS);
    }
    ~Flip() override { for (Card& c : card_) c.tex.release(); }

    void step(int dir) {
        if (!n || closing_) return;
        from_ = position();
        target_ += dir;
        moveT0_ = wm::nowMs();
    }

    void finish(bool commit) {
        if (closing_) return;
        closing_ = true;
        if (commit && n) {
            Window* w = card_[wrap(target_)].win;
            if (alive(w)) { wm::restore(w); wm::focus(w); }
        } else target_ = 0;
        from_ = position();
        closeT0_ = wm::nowMs();
    }

    void onTimer() override {
        if (closing_ && wm::nowMs() - closeT0_ >= (u64)OPEN_MS) { destroy(); return; }
        invalidate();
    }

    void onMouse(const MouseEvent& e) override {
        if (e.type == MOUSE_WHEEL) step(e.wheel < 0 ? 1 : -1);
        else if (e.type == MOUSE_UP && e.button == BTN_LEFT) finish(true);
        else if (e.type == MOUSE_UP && e.button == BTN_RIGHT) finish(false);
    }

    void paint(Painter& p) override {
        wm::paintWallpaperIn(p, frame);
        float open = ease((wm::nowMs() - t0_) / (float)OPEN_MS);
        if (closing_) open *= 1 - ease((wm::nowMs() - closeT0_) / (float)OPEN_MS);
        bool aero = theme().skin == SKIN_AERO;
        p.fill(Rect(0, 0, frame.w, frame.h), aero ? rgba(0x000A18, (u32)(120 * open)) : rgba(0xF4F6EC, (u32)(110 * open)));
        if (!n) return;
        float at = position();
        // Дальние раньше ближних. Карточка, что только что ушла вперёд, рисуется последней.
        for (int d = n - 1; d >= -1; --d) {
            int slot = ifloor(at) + 1 + d;
            float depth = slot - at;
            const Card& c = card_[wrap(slot)];
            if (d == 0 && n == 1) continue;        // единственное окно стоит впереди
            Pose real = { c.win->frame.x + c.win->frame.w / 2.0f - frame.x - frame.w / 2.0f, c.win->frame.y + c.win->frame.h / 2.0f - frame.y - frame.h / 2.0f, 0, 0, c.win->minimized ? 0.0f : 1.0f };
            // Передняя карточка улетает и тут же проступает в хвосте стопки: там её ещё нет.
            float tail = d == n - 1 ? fclamp(n - depth, 0, 1) : 1;
            Pose q = blend(real, aero ? stack(depth) : ribbon(depth), open);
            q.alpha *= tail;
            drawCard(p.surface(), c.tex, q, c.win->frame.w / 2.0f, c.win->frame.h / 2.0f, frame.w / 2.0f, frame.h / 2.0f);
        }
        const Card& top = card_[wrap(target_)];
        p.setAlpha((u32)(255 * open));
        Rect cap(0, frame.h - 120, frame.w, 44);
        int tw = textWidth(fonts().title, top.win->title);
        Rect pill((frame.w - tw) / 2 - 30, cap.y - 4, tw + 60, 52);
        p.fillRound(pill, 26, aero ? rgba(0x04101C, 150) : rgba(0xFFFEF8, 200));
        p.textIn(cap, top.win->title, fonts().title, aero ? rgb(0xF4FCFF) : theme().text, AL_CENTER | AL_VCENTER);
        p.setAlpha(255);
    }

private:
    struct Card { Window* win = nullptr; Surface tex; };
    Card card_[MAX_CARDS];
    float from_ = 0;
    int target_ = 0;
    u64 t0_ = 0, moveT0_ = 0, closeT0_ = 0;
    bool closing_ = false;

    static bool alive(Window* w) { for (int i = 0; i < wm::count(); ++i) if (wm::at(i) == w && !w->dead) return true; return false; }
    int wrap(int i) const { return ((i % n) + n) % n; }
    float position() const { return from_ + (target_ - from_) * ease((wm::nowMs() - moveT0_) / (float)MOVE_MS); }

    // d - сколько карточек впереди: 0 передняя, меньше нуля - улетающая на зрителя.
    Pose stack(float d) const {
        float w = frame.w;
        Pose q = { w * 0.13f - d * w * 0.115f, frame.h * 0.07f - d * frame.h * 0.05f, 120 + d * 330, 0.62f, 1 };
        if (d < 0) { q.x += -d * w * 0.35f; q.y += -d * frame.h * 0.25f; q.alpha = 1 + d; }
        if (d > 5) q.alpha = fmaxf_(0, 1 - (d - 5) * 0.5f);
        return q;
    }
    Pose ribbon(float d) const {
        Pose q = { d * frame.w * 0.34f, -20, 520 + (d < 0 ? -d : d) * 260, 0, 1 - 0.18f * (d < 0 ? -d * 4 : d) };
        return q;
    }
};
Flip* g_flip = nullptr;

bool live() {
    for (int i = 0; g_flip && i < wm::count(); ++i) if (wm::at(i) == g_flip && !g_flip->dead) return true;
    g_flip = nullptr;
    return false;
}
}

bool flipOpen() { return live(); }
void flipStep(int dir) {
    if (live()) { g_flip->step(dir); return; }
    Flip* f = new Flip();
    if (!f->n) { delete f; return; }
    g_flip = f;
    wm::add(f, false);
    if (f->n > 1) f->step(dir);
}
void flipCommit() { if (live()) g_flip->finish(true); }
void flipCancel() { if (live()) g_flip->finish(false); }
}
