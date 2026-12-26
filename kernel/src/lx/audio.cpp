// ЫвакОС - /dev/yvak/audio: звук программ Linux в микшер ЫвакОС (категория видео).
// Протокол - yvakaudio.h. Один открытый файл - один поток микшера.
#include "internal.hpp"
#include "yvakaudio.h"
#include "../audio/mixer.hpp"
#include "../audio/mic.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"
#include "../lib/klog.hpp"

namespace yvak::lx {
namespace {
constexpr int O_NONBLOCK = 0x800;
constexpr int POLLIN = 1, POLLOUT = 4, POLLERR = 8;
constexpr u32 DEFAULT_BUFFER_MS = 200;
constexpr u32 MAX_BUFFER_MS = 2000;

struct LxAudio {
    int id = -1;
    u8 hdr[sizeof(ya_open)] = {};
    u32 hdrLen = 0;
    u32 rate = 0, channels = 0;
    u8 part[4] = {};                 // неполный кадр с прошлой записи
    u32 partLen = 0;
};

LxAudio* of(Fd* f) { return static_cast<LxAudio*>(f->obj); }
u32 frameBytes(const LxAudio* a) { return a->channels * 2; }

bool start(LxAudio* a) {
    ya_open o;
    memcpy(&o, a->hdr, sizeof(o));
    if (o.rate < 8000 || o.rate > 192000 || (o.channels != 1 && o.channels != 2)) return false;
    u32 ms = o.bufferMs ? o.bufferMs : DEFAULT_BUFFER_MS;
    if (ms > MAX_BUFFER_MS) ms = MAX_BUFFER_MS;
    a->id = audio::mixer::open("Linux", o.rate, (int)o.channels, audio::mixer::CAT_VIDEO, o.rate * ms / 1000);
    if (a->id < 0) return false;
    a->rate = o.rate; a->channels = o.channels;
    klog::f("lx: звук %u Гц, каналов %u, поток микшера %d\n", o.rate, o.channels, a->id);
    return true;
}

// Кадры в микшер; ждём места, если можно ждать. Сколько кадров принято или ошибка.
i64 pushFrames(Task* t, Fd* f, LxAudio* a, const i16* fr, u32 n) {
    u32 done = 0;
    int spins = 0;
    while (done < n) {
        if (!audio::mixer::alive(a->id)) return -E_IO;
        done += audio::mixer::write(a->id, fr + (u64)done * a->channels, n - done);
        if (done == n) break;
        if (f->flags & O_NONBLOCK) break;
        if (waitTick(t, spins)) break;
    }
    return done;
}
}  // namespace

Fd* audioOpen() {
    void* m = heap::kmalloc(sizeof(LxAudio));
    if (!m) return nullptr;
    Fd* f = fdNew(FD_AUDIO);
    if (!f) { heap::kfree(m); return nullptr; }
    f->obj = new (m) LxAudio();
    return f;
}

void audioClose(Fd* f) {
    LxAudio* a = of(f);
    if (!a) return;
    if (a->id >= 0) audio::mixer::close(a->id);
    heap::kfree(a);
    f->obj = nullptr;
}

i64 audioWrite(Task* t, Fd* f, const char* data, u64 n) {
    LxAudio* a = of(f);
    if (!a) return -E_BADF;
    u64 used = 0;
    if (a->id < 0) {
        while (a->hdrLen < sizeof(ya_open) && used < n) a->hdr[a->hdrLen++] = (u8)data[used++];
        if (a->hdrLen < sizeof(ya_open)) return (i64)used;
        if (!start(a)) return -E_INVAL;
    }
    u32 fb = frameBytes(a);
    // Добрать неполный кадр с прошлого раза.
    if (a->partLen) {
        while (a->partLen < fb && used < n) a->part[a->partLen++] = (u8)data[used++];
        if (a->partLen < fb) return (i64)used;
        i16 one[2];
        memcpy(one, a->part, fb);
        i64 r = pushFrames(t, f, a, one, 1);
        if (r <= 0) return used ? (i64)used - fb + a->partLen : (r ? r : -E_AGAIN);
        a->partLen = 0;
    }
    u64 frames = (n - used) / fb;
    if (frames) {
        // Отсчёты могут быть не выровнены: копируем кусками в выровненный буфер.
        alignas(8) i16 buf[2048];
        u64 perChunk = sizeof(buf) / fb;
        u64 sent = 0;
        while (sent < frames) {
            u64 k = frames - sent < perChunk ? frames - sent : perChunk;
            memcpy(buf, data + used + sent * fb, k * fb);
            i64 r = pushFrames(t, f, a, buf, (u32)k);
            if (r < 0) return sent || used ? (i64)(used + sent * fb) : r;
            sent += (u64)r;
            if ((u64)r < k) break;
        }
        if (!sent && !used) return -E_AGAIN;
        used += sent * fb;
        if (sent < frames) return (i64)used;
    }
    // Хвост меньше кадра - до следующей записи.
    while (used < n && a->partLen < fb) a->part[a->partLen++] = (u8)data[used++];
    return (i64)used;
}

i64 audioRead(Fd* f, char* data, u64 n) {
    LxAudio* a = of(f);
    if (!a) return -E_BADF;
    if (n < sizeof(ya_state)) return -E_INVAL;
    ya_state s{};
    if (a->id >= 0) { s.queued = audio::mixer::queued(a->id); s.rate = a->rate; }
    memcpy(data, &s, sizeof(s));
    return sizeof(s);
}

int audioPollMask(Fd* f) {
    LxAudio* a = of(f);
    if (!a) return POLLERR;
    int m = POLLIN;
    if (a->id < 0 || audio::mixer::space(a->id) > 0) m |= POLLOUT;
    return m;
}

// ---- /dev/yvak/mic ----
// Открыл - микрофон слушает, закрыл - отпустил. Каждый открытый файл - свой читатель,
// так браузер и Диктофон не отнимают отсчёты друг у друга.
struct LxMic { int id = -1; };
LxMic* micOf(Fd* f) { return static_cast<LxMic*>(f->obj); }

Fd* micOpen() {
    int id = audio::mic::open();
    if (id < 0) return nullptr;
    void* m = heap::kmalloc(sizeof(LxMic));
    if (!m) { audio::mic::close(id); return nullptr; }
    Fd* f = fdNew(FD_MIC);
    if (!f) { heap::kfree(m); audio::mic::close(id); return nullptr; }
    LxMic* x = new (m) LxMic();
    x->id = id;
    f->obj = x;
    klog::f("lx: микрофон открыт (%s)\n", audio::mic::name());
    return f;
}

void micClose(Fd* f) {
    LxMic* x = micOf(f);
    if (!x) return;
    audio::mic::close(x->id);
    heap::kfree(x);
    f->obj = nullptr;
}

i64 micRead(Task* t, Fd* f, char* data, u64 n) {
    LxMic* x = micOf(f);
    if (!x) return -E_BADF;
    u64 want = n / 2;
    if (!want) return -E_INVAL;
    if (want > 4096) want = 4096;
    alignas(8) i16 buf[4096];
    int spins = 0;
    for (;;) {
        u32 got = audio::mic::read(x->id, buf, (u32)want);
        if (got) { memcpy(data, buf, (u64)got * 2); return (i64)got * 2; }
        if (f->flags & O_NONBLOCK) return -E_AGAIN;
        if (waitTick(t, spins)) return -E_INTR;
    }
}

int micPollMask(Fd* f) {
    LxMic* x = micOf(f);
    if (!x) return POLLERR;
    return audio::mic::pending(x->id) ? POLLIN : 0;
}
}
