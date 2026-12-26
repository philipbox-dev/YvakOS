// ЫвакОС - живая сцена из фигур (см. scene.hpp).
#include "scene.hpp"
#include "applist.hpp"

namespace yvak::desk {

void Scene::add(int kind, float bx, float by, float ax, float ay, float sp, float ph, float size, u32 color, float rot) {
        if (n >= N) return;
        sh[n].spr.release();
        sh[n++] = { kind, bx * u, by * u, ax * u, ay * u, sp, ph, size * u, rot, color, Rect(), { 0, 0, 0, 0 }, false, Surface(), 0, 0 };
    }

void Scene::build(int w, int h) {
        W = w; H = h; u = (float)h / 1080.0f;
        dropSprites();
        dark = themeDark();
        INK = dark ? 0x07090E : 0x161B26;
        BG = dark ? 0x161D2B : 0xEFE6D3;
        n = 0;
        float fw = (float)w / u;
        add(BLOCK, 150, 150, 46, 18, 0.21f, 0.0f, 150, NAVY);
        add(SQUARE, 640, 250, 24, 30, 0.33f, 1.3f, 120, GOLD, 0.35f);
        add(DISC, fw - 250, 760, 30, 26, 0.17f, 2.0f, 300, RED);
        add(DOT, fw - 560, 230, 60, 40, 0.45f, 0.7f, 26, dark ? 0xE9DFC9 : INK);
        add(RING, 300, 820, 34, 22, 0.27f, 3.1f, 92, TEAL);
        add(TRI, fw - 420, 380, 30, 40, 0.24f, 4.2f, 110, BLUE, 0.2f);
        add(PLUS, fw - 300, 170, 22, 18, 0.38f, 5.0f, 54, GOLD, 0.1f);
        add(WAVE, 120, 560, 10, 14, 0.9f, 0.0f, 360, RED);
        add(DOT, 520, 930, 40, 20, 0.52f, 2.4f, 18, GOLD);
        add(SQUARE, fw - 760, 930, 26, 16, 0.29f, 0.4f, 70, PAPER, -0.3f);
        add(PLUS, 80, 360, 14, 24, 0.31f, 1.9f, 34, BLUE, 0.6f);
        base.release();
        t0 = wm::nowMs();
    }

// Подложка рисуется в настоящих пикселях того, кто её кладёт. Раньше она была в точках,
// и на 200% каждый кадр экрана входа растягивал её билинейно: 25 тактов на пиксель,
// три четверти всего времени кадра ушли на копию неподвижного фона.
bool Scene::makeBase(int scale) {
        base.release();
        if (!base.alloc(W * scale, H * scale)) return false;
        base.scale = scale;
        Painter p(base);
        p.fill(Rect(0, 0, W, H), rgb(BG));
        int step = (int)(32 * u);
        Color dc = dark ? rgba(0xE9DFC9, 26) : rgba(0x161B26, 38);
        for (int y = step / 2; y < H; y += step)
            for (int x = step / 2; x < W; x += step) p.fillCircle((float)x, (float)y, 1.6f * u, dc);
        return true;
    }

Scene::~Scene() { base.release(); dropSprites(); }

void Scene::dropSprites() { for (int i = 0; i < N; ++i) sh[i].spr.release(); }

float Scene::now() const { return (float)(wm::nowMs() - t0) / 1000.0f; }

void Scene::place(const Shape& s, float t, float& x, float& y, float& ang, float& k) const {
        float a = t * s.sp + s.ph;
        x = s.bx + s.ax * sinf_(a);
        y = s.by + s.ay * cosf_(a * 0.8f + 0.5f);
        if (push > 0) {
            float dx = x - cx, dy = y - cy;
            float d = sqrtf_(dx * dx + dy * dy);
            float reach = 360 * u;
            if (d < reach && d > 0.5f) {
                float f = (1.0f - d / reach) * push * 90 * u / d;
                x += dx * f; y += dy * f;
            }
        }
        ang = s.rot + (s.kind == SQUARE || s.kind == TRI || s.kind == PLUS ? t * s.sp * 0.6f : 0.0f);
        if (s.kind == WAVE) ang = t * WAVE_SPEED;   // у волны вместо поворота бежит фаза
        k = sprited(s) ? 1.0f : 1.0f + 0.04f * sinf_(a * 1.7f);
        // Рисуем ровно то состояние, по которому решаем о перерисовке: иначе соседняя
        // фигура, задев эту, перерисует её кусок со сдвигом на долю точки, и будет шов.
        int q[4];
        quantize(s, x, y, ang, k, q);
        x = q[0] / STEPS; y = q[1] / STEPS;
        float r = s.size > 0 ? s.size : 1;
        k = q[2] / (STEPS * r);
        ang = q[3] / (STEPS * edgeReach(s));
    }

// На сколько точек сдвигается край фигуры при повороте на радиан. У волны это её высота.
float Scene::edgeReach(const Shape& s) const {
        if (s.kind == WAVE) return WAVE_AMP * u;
        return (s.size > 0 ? s.size : 1) * 1.5f;
    }

void Scene::quantize(const Shape& s, float x, float y, float ang, float k, int q[4]) const {
        float r = s.size > 0 ? s.size : 1;
        auto rnd = [](float v) { return (int)(v >= 0 ? v + 0.5f : v - 0.5f); };
        q[0] = rnd(x * STEPS);
        q[1] = rnd(y * STEPS);
        q[2] = rnd(r * k * STEPS);              // радиус с дыханием
        q[3] = rnd(ang * edgeReach(s) * STEPS); // путь края при повороте или фаза волны
    }

void Scene::stateKey(const Shape& s, float t, int key[4]) const {
        float x, y, ang, k;
        place(s, t, x, y, ang, k);
        quantize(s, x, y, ang, k, key);
    }

Rect Scene::bounds(const Shape& s, float t) const {
        float x, y, ang, k; place(s, t, x, y, ang, k);
        float r = s.size * k;
        float ext;
        switch (s.kind) {
            case BLOCK: ext = r * 1.6f; break;
            case WAVE: ext = r * 0.55f; break;
            default: ext = r * 1.5f; break;
        }
        int sh = (int)(14 * u) + 4;
        if (s.kind == BLOCK) return Rect((int)(x - r * 1.4f) - 4, (int)(y - r * 0.5f) - 4, (int)(r * 2.8f) + 8 + sh, (int)r + 8 + sh);
        if (s.kind == WAVE) return Rect((int)x - 8, (int)(y - 50 * u) - 8, (int)s.size + 16 + sh, (int)(100 * u) + 16 + sh);
        return Rect((int)(x - ext) - 4, (int)(y - ext) - 4, (int)(2 * ext) + 8 + sh, (int)(2 * ext) + 8 + sh);
    }

void Scene::poly(Painter& p, const float* xy, int cnt, float cx, float cy, float bw, float shOff, Color fill) {
        float t[16], o[16];
        for (int i = 0; i < cnt; ++i) { t[2 * i] = xy[2 * i] + shOff; t[2 * i + 1] = xy[2 * i + 1] + shOff; }
        p.polygon(t, cnt, rgb(INK));
        for (int i = 0; i < cnt; ++i) {
            float dx = xy[2 * i] - cx, dy = xy[2 * i + 1] - cy;
            float l = sqrtf_(dx * dx + dy * dy); float f = l > 1 ? (l + bw * 1.6f) / l : 1;
            o[2 * i] = cx + dx * f; o[2 * i + 1] = cy + dy * f;
        }
        p.polygon(o, cnt, rgb(INK));
        p.polygon(xy, cnt, fill);
    }

bool Scene::makeSprite(Shape& s, int scale, float x, float y) {
        Rect b = bounds(s, frameT);
        s.spr.release();
        if (!s.spr.alloc(b.w * scale, b.h * scale)) return false;
        s.spr.scale = scale;
        s.spr.clear(0);
        s.sprDx = (float)b.x - x; s.sprDy = (float)b.y - y;
        Painter sp(s.spr);
        drawAt(sp, s, x - (float)b.x, y - (float)b.y, 0, 1);
        return true;
    }

void Scene::drawShape(Painter& p, Shape& s, float t) {
        float x, y, ang, k; place(s, t, x, y, ang, k);
        int sc = p.surface().scale;
        if (sprited(s) && ((s.spr.px && s.spr.scale == sc) || makeSprite(s, sc, x, y))) {
            auto rnd = [](float v) { return (int)(v >= 0 ? v + 0.5f : v - 0.5f); };
            p.blitPixels(s.spr, rnd((x + s.sprDx) * (float)sc), rnd((y + s.sprDy) * (float)sc));
            return;
        }
        drawAt(p, s, x, y, ang, k);
    }

void Scene::drawAt(Painter& p, const Shape& s, float x, float y, float ang, float k) {
        float r = s.size * k, bw = 5 * u, so = 14 * u;
        Color c = rgb(s.color);
        switch (s.kind) {
        case BLOCK: {
            Rect rr((int)(x - r * 1.4f), (int)(y - r * 0.5f), (int)(r * 2.8f), (int)r);
            p.fillRound(rr.offset((int)so, (int)so), 18 * u, rgb(INK));
            p.fillRound(rr, 18 * u, c);
            p.strokeRound(rr, 18 * u, bw, rgb(INK));
            break;
        }
        case DISC: case DOT:
            if (s.kind == DOT) { p.fillCircle(x, y, r, c); break; }
            p.fillCircle(x + so, y + so, r, rgb(INK));
            p.fillCircle(x, y, r, c);
            p.strokeCircle(x, y, r - bw / 2, bw, rgb(INK));
            break;
        case RING:
            p.strokeCircle(x + so * 0.7f, y + so * 0.7f, r, 30 * u, rgb(INK));
            p.strokeCircle(x, y, r, 30 * u, rgb(INK));
            p.strokeCircle(x, y, r, 30 * u - 2 * bw, c);
            break;
        case SQUARE: case TRI: {
            int cnt = s.kind == SQUARE ? 4 : 3;
            float xy[8];
            for (int i = 0; i < cnt; ++i) {
                float a = ang + 6.2831853f * i / cnt;
                float rr = s.kind == SQUARE ? r * 0.72f : r * 0.8f;
                xy[2 * i] = x + rr * cosf_(a); xy[2 * i + 1] = y + rr * sinf_(a);
            }
            poly(p, xy, cnt, x, y, bw, so * 0.8f, c);
            break;
        }
        case PLUS: {
            float a = r, b = r * 0.34f, base[24] = { -b, -a, b, -a, b, -b, a, -b, a, b, b, b, b, a, -b, a, -b, b, -a, b, -a, -b, -b, -b };
            float xy[24], ca = cosf_(ang), sa = sinf_(ang);
            for (int i = 0; i < 12; ++i) { xy[2 * i] = x + base[2 * i] * ca - base[2 * i + 1] * sa; xy[2 * i + 1] = y + base[2 * i] * sa + base[2 * i + 1] * ca; }
            float tt[24], oo[24];
            for (int i = 0; i < 12; ++i) { tt[2 * i] = xy[2 * i] + so * 0.6f; tt[2 * i + 1] = xy[2 * i + 1] + so * 0.6f; }
            p.polygon(tt, 12, rgb(INK));
            float A = a + bw, B = b + bw, ob[24] = { -B, -A, B, -A, B, -B, A, -B, A, B, B, B, B, A, -B, A, -B, B, -A, B, -A, -B, -B, -B };
            for (int i = 0; i < 12; ++i) { oo[2 * i] = x + ob[2 * i] * ca - ob[2 * i + 1] * sa; oo[2 * i + 1] = y + ob[2 * i] * sa + ob[2 * i + 1] * ca; }
            p.polygon(oo, 12, rgb(INK));
            p.polygon(xy, 12, c);
            break;
        }
        case WAVE: {
            int seg = 24;
            float px0 = 0, py0 = 0;
            for (int pass = 0; pass < 3; ++pass) {
                for (int i = 0; i <= seg; ++i) {
                    float fx = x + s.size * i / seg;
                    float fy = y + WAVE_AMP * u * sinf_(i * 0.55f - ang);
                    float ox = pass == 0 ? so * 0.6f : 0;
                    if (i) p.line(px0 + ox, py0 + ox, fx + ox, fy + ox, pass == 2 ? 10 * u : 10 * u + 2 * bw, pass == 2 ? c : rgb(INK));
                    px0 = fx; py0 = fy;
                }
            }
            break;
        }
        }
    }

void Scene::paint(Painter& p) {
        int sc = p.surface().scale;
        if ((base.px && base.scale == sc) || makeBase(sc)) p.blit(base, 0, 0);
        float t = time();
        for (int i = 0; i < n; ++i) {
            Rect b = bounds(sh[i], t);
            if (p.visible(b)) drawShape(p, sh[i], t);
        }
    }


namespace {
Scene* g_live = nullptr;
bool g_on = false;
u64 g_last = 0;
}

bool liveWallpaper() { return g_on; }

void setLiveWallpaper(bool on) {
    g_on = on;
    setCfgInt("wall.live", on ? 1 : 0);
    if (on) {
        if (!g_live) g_live = new Scene();
        g_live->build(wm::screenW(), wm::screenH());
        // Первый кадр рисуется целиком, иначе под фигурами остаются куски
        // прежних обоев: дальше обновляются только изменившиеся места.
        Surface* w = const_cast<Surface*>(wallpaperSurface());
        if (w && w->px) {
            Painter p(*w);
            g_live->animate([](Rect) {});
            g_live->paint(p);
        }
    } else if (g_live) {
        delete g_live; g_live = nullptr;
        setWallpaper(wallpaperCurrent());
    }
    wm::damageAll();
}

void liveWallpaperTick() {
    // Живой фон рисует логическими точками по общему холсту, а у разной плотности холст другой.
    if (!g_on || !g_live || wm::mixedDensity()) return;
    u64 now = wm::nowMs();
    if (now - g_last < 33) return;
    g_last = now;

    Surface* w = const_cast<Surface*>(wallpaperSurface());
    if (!w || !w->px) return;
    ui::Point c = wm::cursorPos();
    g_live->setCursor(c.x, c.y, 1.0f);

    // Сцена рисуется прямо в поверхность обоев, а изменившиеся куски
    // отдаются оконной системе: так фон живёт, а окна поверх не мигают.
    Painter p(*w);
    Rect dirty[Scene::N * 2];
    int nd = 0;
    g_live->animate([&](Rect r) { if (nd < Scene::N * 2) dirty[nd++] = r; });
    for (int i = 0; i < nd; ++i) {
        Painter::State st = p.save();
        p.clipRect(dirty[i]);
        g_live->paint(p);
        p.restore(st);
        desktopDamage(dirty[i]);
        wm::damage(dirty[i]);
    }
}

}
