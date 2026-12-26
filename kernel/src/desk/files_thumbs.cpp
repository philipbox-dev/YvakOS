// ЫвакОС - миниатюры картинок (см. files_thumbs.hpp).
#include "files_thumbs.hpp"
#include "fileutil.hpp"
#include "photo_loader.hpp"
#include "../ui/image.hpp"
#include "../mem/heap.hpp"
#include "../media/media.hpp"
#include "../media/player.hpp"

namespace yvak::desk {
namespace {
constexpr int SLOTS = 160;
constexpr u64 BUDGET = 24ull << 20;          // байт на все миниатюры
constexpr u64 MAX_FILE = 48ull << 20;        // больше не декодируем: и долго, и памяти жалко
constexpr int QUEUE = 64;

struct Thumb { fs::Node* f; u64 size; int side, scale; Surface s; u64 used; bool failed; };
Thumb g_t[SLOTS];
u64 g_clock = 0, g_bytes = 0;

struct Want { fs::Node* f; int side, scale; };
Want g_q[QUEUE];
int g_nq = 0;

// Картинки разбираются в потоках photo_loader, здесь только список ожидаемых.
constexpr int LOADING = 24;
struct Loading { u64 key; fs::Node* f; u64 size; int side, scale; };
Loading g_loading[LOADING];
int g_nl = 0;

u64 bytesOf(const Surface& s) { return (u64)s.w * (u64)s.h * 4; }

void drop(Thumb& t) {
    g_bytes -= bytesOf(t.s);
    t.s.release();
    t.f = nullptr;
}

Thumb* find(fs::Node* f, int side, int scale) {
    for (Thumb& t : g_t) if (t.f == f && t.side == side && t.scale == scale) return &t;
    return nullptr;
}

// Самая давно нужная миниатюра уходит первой, пока не влезет новая.
Thumb& freeSlot(u64 need) {
    for (;;) {
        Thumb* old = nullptr;
        Thumb* empty = nullptr;
        for (Thumb& t : g_t) {
            if (!t.f) { if (!empty) empty = &t; continue; }
            if (!old || t.used < old->used) old = &t;
        }
        if (empty && g_bytes + need <= BUDGET) return *empty;
        if (!old) return g_t[0];
        drop(*old);
    }
}

void enqueue(fs::Node* f, int side, int scale) {
    for (int i = 0; i < g_nl; ++i) if (g_loading[i].f == f && g_loading[i].side == side && g_loading[i].scale == scale) return;
    for (int i = 0; i < g_nq; ++i) if (g_q[i].f == f && g_q[i].side == side && g_q[i].scale == scale) return;
    // Свежие просьбы важнее: это то, что сейчас на экране.
    if (g_nq == QUEUE) { for (int i = 1; i < QUEUE; ++i) g_q[i - 1] = g_q[i]; --g_nq; }
    g_q[g_nq++] = { f, side, scale };
}

// Уменьшить картинку в слот, сохранив пропорции.
void fit(Thumb& slot, const Surface& full, u64 px, int scale) {
    if (!full.px || full.w <= 0 || full.h <= 0) { slot.failed = true; return; }
    int tw = (int)px, th = (int)px;
    if (full.w >= full.h) th = imax(1, (int)((i64)full.h * tw / full.w));
    else tw = imax(1, (int)((i64)full.w * th / full.h));
    if (slot.s.alloc(tw, th)) {
        slot.s.scale = scale;
        scaleInto(full, slot.s, false);
        g_bytes += bytesOf(slot.s);
    } else slot.failed = true;
}

bool decodeBytes(const u8* data, u64 n, Surface& out) { return data && n && decodeImage(data, n, out); }

// Кадр видео с десятой части длины, но не дальше 10 секунд: первый кадр часто чёрный.
bool videoFrame(fs::Node* f, Thumb& slot, u64 px, int scale) {
    media::Player* p = media::openVideoFrames(media::fsrc::openNode(f), f->name);
    if (!p) return false;
    u64 dur = p->durationMs();
    u64 at = dur / 10 < 10000 ? dur / 10 : 10000;
    p->seekMs(at);
    p->pump(wm::nowMs());
    fit(slot, p->frame(), px, scale);
    delete p;
    return !slot.failed;
}

// Обложка из тегов mp3, flac, m4a.
bool audioCover(fs::Node* f, Thumb& slot, u64 px, int scale) {
    media::Source* s = media::fsrc::openNode(f);
    if (!s) return false;
    media::Tags tg{};
    Surface full;
    bool ok = media::readTags(s, f->name, tg, true) && decodeBytes(tg.cover, tg.coverLen, full);
    if (tg.cover) freeBytes(tg.cover);
    delete s;
    if (ok) fit(slot, full, px, scale);
    full.release();
    return ok && !slot.failed;
}

Thumb& newSlot(fs::Node* f, int side, int scale, u64 size) {
    u64 px = (u64)side * scale;
    Thumb& slot = freeSlot(px * px * 4);
    slot = Thumb();
    slot.f = f; slot.side = side; slot.scale = scale; slot.size = size; slot.used = ++g_clock;
    return slot;
}

// Готовое от загрузчика. true, если есть что перерисовать.
bool collect() {
    photoload::Done d;
    bool any = false;
    while (photoload::take(&g_t, d)) {
        int i = 0;
        while (i < g_nl && g_loading[i].key != d.key) ++i;
        if (i == g_nl) { d.small.release(); continue; }
        Loading l = g_loading[i];
        g_loading[i] = g_loading[--g_nl];
        Thumb& slot = newSlot(l.f, l.side, l.scale, l.size);
        slot.failed = !d.ok;
        slot.s = d.small;
        g_bytes += bytesOf(slot.s);
        any = true;
    }
    return any;
}

// false - загрузчик занят, просьбу надо повторить позже.
bool build(const Want& w) {
    if (find(w.f, w.side, w.scale) || fs::gone(w.f)) return true;
    u64 px = (u64)w.side * w.scale;
    u64 size = fs::sizeOf(w.f);
    if (isVideoFile(w.f)) { Thumb& slot = newSlot(w.f, w.side, w.scale, size); if (!videoFrame(w.f, slot, px, w.scale)) slot.failed = true; return true; }
    if (media::isAudioName(w.f->name)) { Thumb& slot = newSlot(w.f, w.side, w.scale, size); if (!audioCover(w.f, slot, px, w.scale)) slot.failed = true; return true; }
    if (size > MAX_FILE) { newSlot(w.f, w.side, w.scale, size).failed = true; return true; }
    if (g_nl == LOADING) return false;
    u64 key = photoload::request(&g_t, w.f, photoload::P_FIT, w.side, w.side, w.scale, false);
    if (!key) return false;
    g_loading[g_nl++] = { key, w.f, size, w.side, w.scale };
    return true;
}
}

bool isVideoFile(fs::Node* f) { return f && !f->isDir && media::isVideoName(f->name); }
bool thumbable(fs::Node* f) { return f && !f->isDir && (isImage(f) || isVideoFile(f) || media::isAudioName(f->name)); }

const Surface* fileThumb(fs::Node* f, int side, int scale) {
    if (!thumbable(f)) return nullptr;
    Thumb* t = find(f, side, scale);
    if (t && t->size != fs::sizeOf(f)) { drop(*t); t = nullptr; }
    if (!t) { enqueue(f, side, scale); return nullptr; }
    t->used = ++g_clock;
    return t->failed || !t->s.px ? nullptr : &t->s;
}

bool thumbPump(int budgetMs) {
    bool any = collect();
    if (!g_nq) return any;
    u64 until = wm::nowMs() + (u64)budgetMs;
    do {
        Want w = g_q[g_nq - 1];
        int loading = g_nl;
        if (!build(w)) break;
        --g_nq;
        if (g_nl == loading) any = true;
    } while (g_nq && wm::nowMs() < until);
    return any;
}

bool thumbPending() { return g_nq > 0 || g_nl > 0; }

void thumbForget(fs::Node* f) {
    for (Thumb& t : g_t) if (t.f == f) drop(t);
    for (int i = 0; i < g_nl; ++i) if (g_loading[i].f == f) {
        photoload::cancel(&g_t, g_loading[i].key);
        g_loading[i--] = g_loading[--g_nl];
    }
    for (int i = 0; i < g_nq; ++i) if (g_q[i].f == f) g_q[i--] = g_q[--g_nq];
}
}
