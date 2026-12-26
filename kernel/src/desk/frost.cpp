// ЫвакОС - замёрзшее стекло, см. frost.hpp.
#include "frost.hpp"
#include "../ui/boxblur.hpp"
#include "../ui/parallel.hpp"
#include "../ui/winter_sim.hpp"

namespace yvak::desk {
namespace {
using ui::winter::Rng;
constexpr float TAU = 6.2831853f, GROW_SEC = 2.6f;

// Ледяной узор: изогнутая ветка, от неё ветки помельче, как на окне в мороз.
void fern(Painter& p, Rng& g, float x, float y, float angle, float len, float width, int depth) {
    int steps = imax(4, (int)(len / 7));
    float bend = g.in(-0.035f, 0.035f), step = len / (float)steps;
    for (int i = 0; i < steps; ++i) {
        float f = (float)i / (float)steps, nx = x + cosf_(angle) * step, ny = y + sinf_(angle) * step, w = width * (1 - f * 0.8f);
        p.line(x, y, nx, ny, w, rgba(0xFFFFFF, (u32)(200 - 90 * f)));
        if (depth > 0 && i > 0) {
            float side = len * (depth > 1 ? 0.42f : 0.30f) * (1 - f) * g.in(0.7f, 1.15f);
            if (side > 5) { fern(p, g, nx, ny, angle + 0.95f, side, w * 0.6f, depth - 1); fern(p, g, nx, ny, angle - 0.95f, side, w * 0.6f, depth - 1); }
        }
        x = nx; y = ny; angle += bend;
    }
}
u32 lerp(u32 a, u32 b, u32 k) {     // k от 0 до 256
    u32 i = 256 - k;
    return ((((a & 0xFF00FFu) * i + (b & 0xFF00FFu) * k) >> 8) & 0xFF00FFu) | ((((a & 0x00FF00u) * i + (b & 0x00FF00u) * k) >> 8) & 0x00FF00u);
}
}

void Frost::release() {
    ice_.release(); out_.release();
    if (level_) freeBytes(level_);
    if (goal_) freeBytes(goal_);
    level_ = goal_ = nullptr;
    sharp_ = nullptr;
}

void Frost::makeIce() {
    int k = ice_.scale, w = ice_.w / k, h = ice_.h / k;
    Surface lace;
    if (!lace.alloc(ice_.w, ice_.h)) return;
    lace.scale = k; lace.clear(0);
    {
        Painter p(lace);
        Rng g; g.s = 20261226;
        for (int i = 0; i < 62; ++i) {
            // Ветки начинаются на краю стекла и растут внутрь.
            float t = g.f(), x, y, a;
            int side = i % 4;
            if (side == 0) { x = t * (float)w; y = (float)h + 4; a = -TAU / 4; }
            else if (side == 1) { x = -4; y = t * (float)h; a = 0; }
            else if (side == 2) { x = (float)w + 4; y = t * (float)h; a = TAU / 2; }
            else { x = t * (float)w; y = -4; a = TAU / 4; }
            fern(p, g, x, y, a + g.in(-0.6f, 0.6f), g.in(0.16f, 0.40f) * (float)h, 2.6f, 2);
        }
        for (int i = 0; i < 90; ++i) {       // отдельные звёздочки посередине
            float x = g.in(0, (float)w), y = g.in(0, (float)h), a = g.in(0, TAU), r = g.in(9, 34);
            for (int arm = 0; arm < 6; ++arm) fern(p, g, x, y, a + (float)arm * TAU / 6, r, 1.3f, 1);
        }
    }
    for (int y = 0; y < ice_.h; ++y) {
        u32* d = ice_.row(y); const u32* l = lace.row(y);
        for (int x = 0; x < ice_.w; ++x) {
            u32 lines = l[x] >> 24, grain = (u32)(x / k) * 374761393u + (u32)(y / k) * 668265263u;
            grain = (grain ^ grain >> 13) * 1274126177u;
            grain = (grain ^ grain >> 16) & 31;
            u32 white = 44 + grain + lines * 120 / 255;
            d[x] = lerp(d[x] & 0xFFFFFFu, 0xEDF5FFu, white) | (90 + grain * 2 + lines * 100 / 255) << 24;
        }
    }
    lace.release();
}

bool Frost::freeze(const Surface& sharp) {
    release();
    sharp_ = &sharp;
    int k = sharp.scale;
    gw_ = sharp.w / k / CELL + 2; gh_ = sharp.h / k / CELL + 2;
    level_ = static_cast<float*>(allocBytes((u64)gw_ * (u64)gh_ * sizeof(float)));
    goal_ = static_cast<float*>(allocBytes((u64)gw_ * (u64)gh_ * sizeof(float)));
    u32* tmp = static_cast<u32*>(allocBytes((u64)imax(sharp.w, sharp.h) * 4));
    if (!level_ || !goal_ || !tmp || !ice_.alloc(sharp.w, sharp.h) || !out_.alloc(sharp.w, sharp.h)) {
        if (tmp) freeBytes(tmp);
        release();
        return false;
    }
    ice_.scale = out_.scale = k;
    for (int y = 0; y < sharp.h; ++y) for (int x = 0; x < sharp.w; ++x) ice_.row(y)[x] = sharp.row(y)[x];
    boxblur::blur(ice_, 14 * k, tmp);
    freeBytes(tmp);
    makeIce();
    float w = (float)gw_, h = (float)gh_;
    for (int y = 0; y < gh_; ++y) for (int x = 0; x < gw_; ++x) {
        float dx = fminf_((float)x, w - 1 - (float)x) / h, dy = fminf_((float)y, (h - 1 - (float)y) * 0.72f) / h, d = fminf_(dx, dy);
        goal_[y * gw_ + x] = fclamp(1.12f - d * 1.75f, 0.42f, 1);
        level_[y * gw_ + x] = 0;
    }
    for (Drop& d : drop_) d.on = false;
    born_ = last_ = ui::wm::nowMs();
    melting_ = false; thaw_ = 0; nTouched_ = 0; lastX_ = -1;
    compose(Rect(0, 0, sharp.w / k, sharp.h / k));
    return true;
}

void Frost::touch(Rect r) {
    if (nTouched_ < MAX_DIRTY) { touched_[nTouched_++] = r; return; }
    touched_[MAX_DIRTY - 1] = touched_[MAX_DIRTY - 1].unite(r);
}

void Frost::rub(float x, float y, float r) {
    int x0 = imax(0, (int)((x - r) / CELL)), x1 = imin(gw_ - 1, (int)((x + r) / CELL) + 1), y0 = imax(0, (int)((y - r) / CELL)), y1 = imin(gh_ - 1, (int)((y + r) / CELL) + 1);
    for (int j = y0; j <= y1; ++j) for (int i = x0; i <= x1; ++i) {
        float dx = (float)(i * CELL) - x, dy = (float)(j * CELL) - y, d = sqrtf_(dx * dx + dy * dy) / r;
        if (d < 1) { float keep = d < 0.6f ? 0 : (d - 0.6f) / 0.4f; float& l = level_[j * gw_ + i]; l = fminf_(l, goal_[j * gw_ + i] * keep); }
    }
    touch(Rect((int)(x - r) - 4, (int)(y - r) - 4, (int)(2 * r) + 9, (int)(2 * r) + 9));
}

void Frost::wipe(float x, float y, float r) {
    if (!ready() || melting_) return;
    if (lastX_ < 0) { lastX_ = x; lastY_ = y; }
    float dx = x - lastX_, dy = y - lastY_, d = sqrtf_(dx * dx + dy * dy);
    int n = iclamp((int)(d / (r * 0.4f)), 1, 60);
    for (int i = 1; i <= n; ++i) rub(lastX_ + dx * (float)i / (float)n, lastY_ + dy * (float)i / (float)n, r);
    lastX_ = x; lastY_ = y;
    // Под широким мазком собирается вода и сбегает каплей.
    static Rng g;
    if (r > 15 && g.f() < d * 0.006f)
        for (Drop& q : drop_) if (!q.on) { q = { x + g.in(-r * 0.7f, r * 0.7f), y + r * 0.6f, g.in(30, 80), g.in(50, 240), g.in(0.2f, 1.4f), true }; break; }
}

void Frost::chill() {
    if (!ready()) return;
    for (int i = 0; i < gw_ * gh_; ++i) level_[i] = fminf_(1, level_[i] + 0.22f);
    phase_ = 0;
    touch(Rect(0, 0, out_.w / out_.scale, out_.h / out_.scale));
}

void Frost::melt(float x, float y) { if (!ready()) return; melting_ = true; mx_ = x; my_ = y; thaw_ = 0; }

int Frost::tick(Rect* dirty, int cap) {
    if (!ready()) return 0;
    u64 now = ui::wm::nowMs();
    float dt = fclamp((float)(now - last_) / 1000.0f, 0, 0.1f), age = (float)(now - born_) / 1000.0f;
    last_ = now;
    int W = out_.w / out_.scale, H = out_.h / out_.scale;
    if (melting_) {
        thaw_ += dt * (float)imax(W, H) * 2.6f;
        for (int j = 0; j < gh_; ++j) for (int i = 0; i < gw_; ++i) {
            float dx = (float)(i * CELL) - mx_, dy = (float)(j * CELL) - my_, d = sqrtf_(dx * dx + dy * dy);
            if (d < thaw_) { float& l = level_[j * gw_ + i]; l -= fminf_(l, dt * 5 * fclamp((thaw_ - d) / 160, 0, 1) + 0.02f); }
        }
        touch(Rect(0, 0, W, H));
    } else if (age < GROW_SEC) {
        float ease = fminf_(1, dt * 2.4f);
        for (int i = 0; i < gw_ * gh_; ++i) level_[i] += (goal_[i] - level_[i]) * ease * (0.25f + goal_[i]);
        touch(Rect(0, 0, W, H));
    } else {
        // Протёртое затягивает понемногу: за тик шестнадцатая часть строк, пачкой по полосе.
        constexpr int BANDS = 16;
        int band = phase_++ % BANDS, y0 = gh_ * band / BANDS, y1 = gh_ * (band + 1) / BANDS, lo = gw_, hi = -1;
        for (int j = y0; j < y1; ++j) for (int i = 0; i < gw_; ++i) {
            float &l = level_[j * gw_ + i], gap = goal_[j * gw_ + i] - l;
            if (gap < 0.01f && gap > -0.01f) continue;
            l += gap > 0 ? fminf_(gap, 0.010f) : fmaxf_(gap, -0.02f);
            lo = imin(lo, i); hi = imax(hi, i);
        }
        if (hi >= lo) touch(Rect((lo - 1) * CELL, (y0 - 1) * CELL, (hi - lo + 3) * CELL, (y1 - y0 + 2) * CELL));
    }
    for (Drop& d : drop_) if (d.on) {
        if (d.pause > 0) { d.pause -= dt; continue; }
        float go = d.v * dt;
        d.y += go; d.left -= go; d.x += sinf_(d.y * 0.09f) * 0.35f;
        rub(d.x, d.y, 4.5f);
        if (d.left <= 0 || d.y > (float)H) d.on = false;
    }
    int n = 0;
    for (int i = 0; i < nTouched_; ++i) {
        Rect r = touched_[i].intersect(Rect(0, 0, W, H));
        if (r.empty()) continue;
        compose(r);
        if (dirty && n < cap) dirty[n++] = r;
    }
    nTouched_ = 0;
    return n;
}

struct FrostJob { Frost* self; Rect r; int pieces; };

void Frost::composeRows(int piece, int, void* ctx) {
    FrostJob& job = *static_cast<FrostJob*>(ctx);
    Frost& f = *job.self;
    int k = f.out_.scale, cell = CELL * k;
    int y0 = (job.r.y + job.r.h * piece / job.pieces) * k, y1 = (job.r.y + job.r.h * (piece + 1) / job.pieces) * k;
    int x0 = job.r.x * k, x1 = job.r.right() * k;
    for (int y = y0; y < y1; ++y) {
        int gy = y / cell;
        float fy = (float)(y % cell) / (float)cell;
        const float *a = f.level_ + gy * f.gw_, *b = a + f.gw_;
        const u32 *s = f.sharp_->row(y), *ice = f.ice_.row(y);
        u32* d = f.out_.row(y);
        for (int x = x0; x < x1;) {
            int gx = x / cell, end = imin(x1, (gx + 1) * cell);
            float l0 = a[gx] + (b[gx] - a[gx]) * fy, l1 = a[gx + 1] + (b[gx + 1] - a[gx + 1]) * fy;
            int v = (int)((l0 + (l1 - l0) * (float)(x - gx * cell) / (float)cell) * 65536), dv = (int)((l1 - l0) * 65536 / (float)cell);
            for (; x < end; ++x, v += dv) {
                // Узор схватывается раньше ровного места, поэтому край инея перистый.
                int m = ((v >> 8) * 330 >> 8) + (int)(ice[x] >> 24) - 190;
                u32 q = (u32)iclamp(m * 2, 0, 256);
                d[x] = 0xFF000000u | lerp(s[x] & 0xFFFFFFu, ice[x] & 0xFFFFFFu, q);
            }
        }
    }
}

void Frost::compose(Rect r) {
    r = r.intersect(Rect(0, 0, out_.w / out_.scale, out_.h / out_.scale));
    if (r.empty()) return;
    FrostJob job{ this, r, 1 };
    if ((i64)r.w * r.h * out_.scale * out_.scale > 200000) { job.pieces = par::pieces(); par::run(composeRows, &job, job.pieces); }
    else composeRows(0, 0, &job);
}
}
