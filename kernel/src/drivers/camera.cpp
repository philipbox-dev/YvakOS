// ЫвакОС - USB-камеры: кто смотрит и последний кадр (см. camera.hpp). Пакеты разбирает xhci_cam.inc.
#include "camera.hpp"
#include "uvc.hpp"
#include "../lib/lock.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"
#include "../ui/image.hpp"

namespace yvak::camera {
namespace {
constexpr int VIEWS = 4, QUALITY = 80;
struct Cam { bool present = false; char name[64] = {}; };
struct View { bool used = false; int cam = -1; };
Cam g_cam[MAX];
View g_view[VIEWS];
Lock g_lock;                                       // короткий: поток USB ждать не должен
int g_want = -1;

struct Shot { u8* data = nullptr; u32 len = 0, seq = 0; int w = 0, h = 0; bool compressed = false; } g_shot;
Mutex g_encode;                                    // пересчёт несжатого кадра, один на всех
u8* g_raw = nullptr;
ui::Surface g_pic;

void copyName(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
bool valid(int v) { return v >= 0 && v < VIEWS && g_view[v].used; }
u32 take(u8* out, u32 cap, u32& seq, int& w, int& h, bool& compressed) {
    Guard g(g_lock);
    if (!g_shot.len || g_shot.seq == seq || g_shot.len > cap) return 0;
    memcpy(out, g_shot.data, g_shot.len);
    seq = g_shot.seq; w = g_shot.w; h = g_shot.h; compressed = g_shot.compressed;
    return g_shot.len;
}
}

int count() { int n = 0; for (const Cam& c : g_cam) n += c.present; return n; }
bool name(int i, char* out, int cap) {
    Guard g(g_lock);
    out[0] = 0;
    if (i < 0 || i >= MAX || !g_cam[i].present) return false;
    copyName(out, g_cam[i].name, cap);
    return true;
}

int open(int i) {
    if (!g_shot.data) {
        u8* p = static_cast<u8*>(ui::allocBytes(FRAME_CAP));
        if (!p) return -1;
        Guard g(g_lock);
        if (!g_shot.data) { g_shot.data = p; p = nullptr; }
        if (p) ui::freeBytes(p);
    }
    Guard g(g_lock);
    if (i < 0 || i >= MAX || !g_cam[i].present) return -1;
    for (int v = 0; v < VIEWS; ++v) {
        if (g_view[v].used) continue;
        g_view[v] = View{ true, i };
        if (g_want != i) { g_want = i; g_shot.len = 0; }
        return v;
    }
    return -1;
}
void close(int view) {
    Guard g(g_lock);
    if (!valid(view)) return;
    g_view[view] = View{};
    g_want = -1;
    for (const View& v : g_view) if (v.used) g_want = v.cam;
    if (g_want < 0) g_shot.len = 0;
}
bool alive(int view) { Guard g(g_lock); return valid(view) && g_view[view].cam == g_want && g_cam[g_want].present; }
bool busy() { return g_want >= 0; }

u32 jpeg(int view, u8* out, u32 cap, u32& seq) {
    if (!alive(view) || g_shot.seq == seq) return 0;
    MutexGuard m(g_encode);
    if (!g_raw && !(g_raw = static_cast<u8*>(ui::allocBytes(FRAME_CAP)))) return 0;
    int w = 0, h = 0;
    bool compressed = false;
    u32 n = take(g_raw, FRAME_CAP, seq, w, h, compressed);
    if (!n) return 0;
    if (compressed) return uvc::fixJpeg(g_raw, n, out, cap);
    if (n < (u32)(w * h * 2)) return 0;
    if (!g_pic.px || g_pic.w != w || g_pic.h != h) { g_pic.release(); if (!g_pic.alloc(w, h)) return 0; }
    for (int y = 0; y < h; ++y) uvc::yuy2Row(g_raw + (u64)y * w * 2, reinterpret_cast<u32*>(g_pic.row(y)), w);
    u64 size = 0;
    u8* j = ui::encodeJpeg(g_pic, QUALITY, size);
    if (!j) return 0;
    u32 got = size <= cap ? (u32)size : 0;
    memcpy(out, j, got);
    ui::freeBytes(j);
    return got;
}

namespace drv {
int wanted() { return g_want; }
void attach(int i, const char* n) { Guard g(g_lock); copyName(g_cam[i].name, n, sizeof(g_cam[i].name)); g_cam[i].present = true; }
void detach(int i) {
    Guard g(g_lock);
    g_cam[i].present = false;
    for (View& v : g_view) if (v.cam == i) v.cam = -1;
    if (g_want == i) { g_want = -1; g_shot.len = 0; }
}
void failed(int i) { Guard g(g_lock); if (g_want == i) { g_want = -1; g_shot.len = 0; } }
void frame(const u8* data, u32 len, int w, int h, bool compressed) {
    Guard g(g_lock);
    if (!g_shot.data || len > FRAME_CAP) return;
    memcpy(g_shot.data, data, len);
    g_shot.len = len; g_shot.w = w; g_shot.h = h; g_shot.compressed = compressed;
    if (!++g_shot.seq) g_shot.seq = 1;
}
}
}
