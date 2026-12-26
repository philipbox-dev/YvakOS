// ЫвакОС - загрузка картинок вне потока интерфейса (см. photo_loader.hpp).
//
// Просьба хранит путь, а не узел: файл могут удалить, пока она ждёт очереди. Читаем
// кусками, между ними замок файловой системы свободен, и интерфейс его не ждёт.
#include "photo_loader.hpp"
#include "fileutil.hpp"
#include "../cpu/smp.hpp"
#include "../lib/lock.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"
#include "../mem/pmm.hpp"
#include "../sched/sched.hpp"
#include "../ui/image.hpp"

namespace yvak::desk::photoload {
namespace {
constexpr int SLOTS = 96, URGENT_RESERVE = 8, MAX_WORKERS = 3, PATH_CAP = 512;
constexpr int READ_AHEAD = 4;                      // столько прочитанных файлов ждут разбора
constexpr u64 MAX_FILE = 64ull << 20, READ_PIECE = 256ull << 10;
constexpr u64 LOW_MEMORY = 1024ull << 20, SPARE_MEMORY = 512ull << 20;
constexpr u32 IDLE_MS = 8;

enum State : u8 { S_FREE, S_WAIT, S_READING, S_READ, S_DECODING, S_DONE };

struct Slot {
    State state = S_FREE;
    volatile bool dead = false;   // отменили, пока поток держит слот
    bool urgent = false;
    Kind kind = P_FIT;
    int w = 0, h = 0, scale = 1;
    const void* owner = nullptr;
    u64 key = 0;
    char path[PATH_CAP];
    u8* data = nullptr;
    u64 size = 0;
    Done done;
};
Slot g_slots[SLOTS];
Lock g_lock;
u64 g_nextKey = 1;
int g_reader = -1, g_workers[MAX_WORKERS], g_workerN = 0;

void drop(Slot& s) {
    if (s.data) freeBytes(s.data);
    s.done.full.release();
    s.done.small.release();
    s.data = nullptr;
    s.done = Done();
    s.dead = false;
    s.state = S_FREE;
}

// Взять самую важную просьбу в состоянии from: сначала срочные, среди них новые, дальше
// по порядку, чтобы миниатюры заполнялись сверху вниз.
Slot* claim(State from, State to) {
    Guard g(g_lock);
    Slot* best = nullptr;
    int ready = 0;
    for (Slot& s : g_slots) {
        if (s.state == S_READ) ++ready;
        if (s.state != from) continue;
        if (!best || (s.urgent != best->urgent ? s.urgent : s.urgent ? s.key > best->key : s.key < best->key)) best = &s;
    }
    if (!best || (from == S_WAIT && ready >= READ_AHEAD && !best->urgent)) return nullptr;
    best->state = to;
    return best;
}

void pass(Slot& s, State next) {
    Guard g(g_lock);
    if (s.dead) drop(s);
    else s.state = next;
}

u8* readFile(const Slot& s, u64& size) {
    fs::Node* f;
    {
        MutexGuard g(fs::treeLock());
        f = fs::lookup(s.path, nullptr);
        size = f && !f->isDir ? fs::sizeOf(f) : 0;
    }
    if (!size || size > MAX_FILE) return nullptr;
    u8* buf = static_cast<u8*>(allocBytes(size));
    if (!buf) return nullptr;
    for (u64 at = 0; at < size && !s.dead;) {
        u64 n = size - at < READ_PIECE ? size - at : READ_PIECE;
        MutexGuard g(fs::treeLock());
        f = fs::lookup(s.path, nullptr);
        if (!f || fs::readAt(f, at, buf + at, n) != (i64)n) { freeBytes(buf); return nullptr; }
        at += n;
    }
    return buf;
}

[[noreturn]] void readerThread() {
    for (;;) {
        Slot* s = claim(S_WAIT, S_READING);
        if (!s) { sched::nap(IDLE_MS); continue; }
        s->data = readFile(*s, s->size);
        pass(*s, s->data ? S_READ : S_DONE);
        for (int i = 0; i < g_workerN; ++i) sched::wake(g_workers[i]);
    }
}

bool shrink(const Surface& full, Slot& s) {
    int w = s.w * s.scale, h = s.h * s.scale;
    if (s.kind == P_VIEW) {
        float k = fitScale(full.w, full.h, s.w, s.h);
        if (k > 0.999f) return true;
        w = scaled(full.w, k) * s.scale;
        h = scaled(full.h, k) * s.scale;
    } else if (s.kind == P_FIT) {
        h = w;
        if (full.w >= full.h) h = imax(1, (int)((i64)full.h * w / full.w));
        else w = imax(1, (int)((i64)full.w * h / full.h));
    }
    if (!s.done.small.alloc(w, h)) return false;
    s.done.small.scale = s.scale;
    scaleInto(full, s.done.small, s.kind == P_COVER);
    return true;
}

[[noreturn]] void workerThread() {
    for (;;) {
        Slot* s = claim(S_READ, S_DECODING);
        if (!s) { sched::nap(IDLE_MS); continue; }
        Surface full;
        if (!s->dead && decodeImage(s->data, s->size, full) && full.px && !s->dead) s->done.ok = shrink(full, *s);
        freeBytes(s->data);
        s->data = nullptr;
        if (s->kind == P_VIEW && s->done.ok) s->done.full = full;
        else full.release();
        pass(*s, S_DONE);
    }
}

bool start() {
    if (g_reader < 0) {
        g_reader = sched::create(readerThread, 64 * 1024);
        if (g_reader < 0) return false;
        sched::setName(g_reader, "Чтение картинок");
    }
    // Каждый разбор держит распакованный снимок целиком, это десятки мегабайт.
    int want = pmm::totalBytes() < LOW_MEMORY ? 1 : iclamp(smp::count() - 1, 1, MAX_WORKERS);
    while (g_workerN < want) {
        int id = sched::create(workerThread, 256 * 1024);
        if (id < 0) break;
        sched::setName(id, "Разбор картинок");
        sched::setAnyCpu(id);
        g_workers[g_workerN++] = id;
    }
    return g_workerN > 0;
}
}

u64 request(const void* owner, fs::Node* f, Kind kind, int w, int h, int scale, bool urgent) {
    if (!f || w <= 0 || h <= 0 || !start()) return 0;
    char path[PATH_CAP];
    fs::pathOf(f, path, sizeof(path));
    u64 key = 0;
    {
        Guard g(g_lock);
        Slot* slot = nullptr;
        int empty = 0;
        for (Slot& s : g_slots) if (s.state == S_FREE) { slot = &s; ++empty; }
        if (!slot || (!urgent && empty <= URGENT_RESERVE)) return 0;
        slot->kind = kind;
        slot->w = w; slot->h = h; slot->scale = scale;
        slot->urgent = urgent;
        slot->owner = owner;
        memcpy(slot->path, path, sizeof(path));
        key = slot->key = slot->done.key = g_nextKey++;
        slot->state = S_WAIT;
    }
    sched::wake(g_reader);
    return key;
}

bool take(const void* owner, Done& out) {
    Guard g(g_lock);
    for (Slot& s : g_slots) {
        if (s.state != S_DONE || s.owner != owner) continue;
        out = s.done;
        s.done = Done();
        drop(s);
        return true;
    }
    return false;
}

namespace {
void cancelIf(const void* owner, u64 key) {
    Guard g(g_lock);
    for (Slot& s : g_slots) {
        if (s.state == S_FREE || s.owner != owner || (key && s.key != key)) continue;
        if (s.state == S_READING || s.state == S_DECODING) s.dead = true;
        else drop(s);
    }
}
}

void cancel(const void* owner, u64 key) { if (key) cancelIf(owner, key); }
void cancelAll(const void* owner) { cancelIf(owner, 0); }
bool roomForSpare() { return pmm::freeBytes() > SPARE_MEMORY; }
}
