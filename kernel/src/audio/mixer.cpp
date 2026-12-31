// ЫвакОС - микшер (см. mixer.hpp).
#include "mixer.hpp"
#include "dsp.hpp"

namespace yvak::audio::mixer {
namespace {
constexpr int Q = 8;                       // лишние биты точности внутри
constexpr i32 CEIL = 32600 << Q;           // потолок лимитера, чуть ниже края 16 бит
constexpr int RELEASE_SHIFT = 10;          // отпускание лимитера: около 20 мс до половины
constexpr u32 CHUNK = 256;                 // кадров за проход, сумма на стеке
constexpr u64 ONE = 1ull << 32;            // шаг фазы при одинаковой частоте

struct Stream {
    bool used = false, sample = false, paused = false, started = false;
    u8 gen = 0;
    char name[32] = {};
    Category cat = CAT_SYSTEM;
    u32 rate = OUT_RATE;
    int channels = 2;
    i16* buf = nullptr;                    // кольцо, у образца сам звук
    bool owned = false;
    u32 cap = 0;                           // мест в кольце, кадров
    volatile u32 head = 0, tail = 0;       // head двигает писатель, tail микшер
    volatile bool flushReq = false;
    volatile u32 flushTo = 0;              // сброс до этой головы, новое после неё живёт
    u64 step = ONE, phase = 0;             // фаза в долях входного кадра, Q32
    int vol = UNITY, pan = 0;
    u32 underruns = 0;
    i32 peak = 0;
};

Stream g_s[MAX_STREAMS];
int g_cat[CAT_COUNT] = { UNITY, UNITY, UNITY, UNITY, UNITY };
int g_master = UNITY;
bool g_dither = true;
int g_duck = UNITY, g_duckLevel = UNITY;
u32 g_duckLeft = 0;                        // кадров приглушения ещё впереди
constexpr int DUCK_STEP = UNITY / 16;      // за один проход в 256 кадров
i32 g_lim = UNITY;
u32 g_limited = 0;
u32 g_rng = 0x1234567u;
i16 g_scope[SCOPE];
u32 g_scopePos = 0;
volatile int g_lock = 0;

struct Guard {
    Guard() { while (__atomic_test_and_set(&g_lock, __ATOMIC_ACQUIRE)) asm volatile("pause"); }
    ~Guard() { __atomic_clear(&g_lock, __ATOMIC_RELEASE); }
};

inline void barrier() { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
inline int clampGain(int g) { return g < 0 ? 0 : g > MAX_GAIN ? MAX_GAIN : g; }
inline i32 iabs(i32 v) { return v < 0 ? -v : v; }

// id = номер места + поколение: старый id после закрытия и нового открытия не подходит.
inline int makeId(int slot) { return slot | (g_s[slot].gen << 8); }
Stream* find(int id) {
    if (id < 0) return nullptr;
    int slot = id & 0xFF;
    if (slot >= MAX_STREAMS) return nullptr;
    Stream& s = g_s[slot];
    return s.used && s.gen == (u8)(id >> 8) ? &s : nullptr;
}

inline u32 queuedOf(const Stream& s) { return (s.head + s.cap - (s.flushReq ? s.flushTo : s.tail)) % s.cap; }

void copyName(char* dst, const char* src) {
    int i = 0;
    for (; src && src[i] && i < 31; ++i) dst[i] = src[i];
    dst[i] = 0;
}

int take(const char* name, u32 rate, int channels, Category cat) {
    if (rate < 8000 || rate > 192000 || (channels != 1 && channels != 2) || cat >= CAT_COUNT) return -1;
    for (int i = 0; i < MAX_STREAMS; ++i) {
        Stream& s = g_s[i];
        if (s.used) continue;
        u8 gen = (u8)(s.gen + 1);
        s = Stream();
        s.gen = gen;
        copyName(s.name, name);
        s.rate = rate;
        s.channels = channels;
        s.cat = cat;
        s.step = ((u64)rate << 32) / OUT_RATE;
        return i;
    }
    return -1;
}

void release(Stream& s) {
    if (s.owned) delete[] s.buf;
    s.buf = nullptr;
    s.owned = false;
    s.used = false;
}

inline void frameAt(const Stream& s, u32 i, i32& l, i32& r) {
    const i16* f = s.buf + (u64)((s.tail + i) % s.cap) * s.channels;
    l = f[0];
    r = s.channels == 2 ? f[1] : l;
}

// Один поток в сумму acc: пересчёт частоты линейной интерполяцией, громкость, панорама.
// pre - музыка и видео до всех громкостей, моно: по нему рисуют эквалайзер. Иначе
// при тихой системе полосы еле шевелились, а трек при этом играл в полную силу.
void addStream(Stream& s, i32* acc, i32* pre, u32 frames) {
    if (s.flushReq) { s.tail = s.flushTo; s.phase = 0; barrier(); s.flushReq = false; }
    s.peak = 0;
    if (s.paused) return;
    u32 q = queuedOf(s);
    i64 g = (i64)s.vol * g_cat[s.cat] >> 16;
    if (s.cat == CAT_MUSIC || s.cat == CAT_VIDEO) g = g * g_duck >> 16;
    g = g * g_master >> 16;
    i64 gl = g * (100 - (s.pan > 0 ? s.pan : 0)) / 100, gr = g * (100 + (s.pan < 0 ? s.pan : 0)) / 100;
    u64 phase = s.phase;
    bool exact = s.step == ONE;
    bool media = s.cat == CAT_MUSIC || s.cat == CAT_VIDEO;
    u32 k = 0;
    i32 peak = 0;
    for (; k < frames; ++k) {
        u32 i = (u32)(phase >> 32);
        if (i >= q) break;
        i32 l, r;
        frameAt(s, i, l, r);
        if (!exact && i + 1 < q) {
            i32 l1, r1;
            frameAt(s, i + 1, l1, r1);
            i32 t = (i32)((phase & 0xFFFFFFFFu) >> 16);
            l += (i32)(((i64)(l1 - l) * t) >> 16);
            r += (i32)(((i64)(r1 - r) * t) >> 16);
        }
        i32 ol = (i32)(((i64)l * gl) >> (16 - Q)), orr = (i32)(((i64)r * gr) >> (16 - Q));
        acc[k * 2] += ol;
        acc[k * 2 + 1] += orr;
        if (media) pre[k] += (l + r) / 2;
        i32 m = iabs(ol) > iabs(orr) ? iabs(ol) : iabs(orr);
        if (m > peak) peak = m;
        phase += s.step;
    }
    s.peak = peak >> Q;
    if (k < frames && !s.sample && s.started) ++s.underruns;
    u32 used = (u32)(phase >> 32);
    if (used > q) used = q;
    phase -= (u64)used << 32;
    if (k < frames) phase &= 0xFFFFFFFFu;
    s.phase = phase;
    barrier();
    s.tail = (s.tail + used) % s.cap;
    if (s.sample && queuedOf(s) == 0) release(s);
}

inline i32 tpdf() {
    g_rng = g_rng * 1664525u + 1013904223u;
    i32 a = (i32)(g_rng >> 24);
    g_rng = g_rng * 1664525u + 1013904223u;
    return a - (i32)(g_rng >> 24);
}

// Мастер: лимитер с мгновенной атакой и плавным отпусканием, дизеринг, 16 бит.
void finish(const i32* acc, i16* out, u32 frames) {
    for (u32 k = 0; k < frames; ++k) {
        i32 l = acc[k * 2], r = acc[k * 2 + 1];
        i32 peak = iabs(l) > iabs(r) ? iabs(l) : iabs(r);
        if (((i64)peak * g_lim >> 16) > CEIL) { g_lim = (i32)(((i64)CEIL << 16) / peak); ++g_limited; }
        l = (i32)((i64)l * g_lim >> 16);
        r = (i32)((i64)r * g_lim >> 16);
        if (g_lim < UNITY) g_lim += ((UNITY - g_lim) >> RELEASE_SHIFT) + 1;
        if (g_lim > UNITY) g_lim = UNITY;
        i32 half = 1 << (Q - 1);
        i32 dl = g_dither ? tpdf() : 0, dr = g_dither ? tpdf() : 0;
        auto to16 = [](i32 v) -> i16 { return (i16)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); };
        i16 ol = to16((l + dl + half) >> Q), orr = to16((r + dr + half) >> Q);
        out[k * 2] = ol;
        out[k * 2 + 1] = orr;
    }
}
}

const char* categoryName(Category c) {
    static const char* const NAMES[CAT_COUNT] = { "система", "музыка", "видео", "голос", "игры" };
    return c < CAT_COUNT ? NAMES[c] : "?";
}

int open(const char* name, u32 rate, int channels, Category cat, u32 bufferFrames) {
    if (bufferFrames < 64 || bufferFrames > 192000 * 10) return -1;
    i16* buf = new i16[(u64)(bufferFrames + 1) * (u32)(channels == 1 ? 1 : 2)];
    if (!buf) return -1;
    Guard g;
    int slot = take(name, rate, channels, cat);
    if (slot < 0) { delete[] buf; return -1; }
    Stream& s = g_s[slot];
    s.buf = buf;
    s.owned = true;
    s.cap = bufferFrames + 1;
    barrier();
    s.used = true;
    return makeId(slot);
}

int openSample(const char* name, const i16* data, u32 frames, u32 rate, int channels, Category cat) {
    if (!data || !frames) return -1;
    Guard g;
    int slot = take(name, rate, channels, cat);
    if (slot < 0) return -1;
    Stream& s = g_s[slot];
    s.buf = const_cast<i16*>(data);
    s.cap = frames + 1;
    s.head = frames;
    s.sample = true;
    barrier();
    s.used = true;
    return makeId(slot);
}

void close(int id) {
    Guard g;
    if (Stream* s = find(id)) release(*s);
}

bool alive(int id) { return find(id) != nullptr; }

void closeCategory(Category cat) {
    Guard g;
    for (Stream& s : g_s) if (s.used && s.cat == cat) release(s);
}

u32 write(int id, const i16* frames, u32 n) {
    Stream* s = find(id);
    if (!s || s->sample) return 0;
    u32 room = s->cap - 1 - (s->head + s->cap - s->tail) % s->cap;
    if (n > room) n = room;
    u32 h = s->head;
    int ch = s->channels;
    for (u32 i = 0; i < n; ++i) {
        for (int c = 0; c < ch; ++c) s->buf[(u64)h * ch + c] = frames[(u64)i * ch + c];
        if (++h == s->cap) h = 0;
    }
    barrier();
    s->head = h;
    if (n) s->started = true;
    return n;
}

u32 space(int id) { Stream* s = find(id); return s && !s->sample ? s->cap - 1 - (s->head + s->cap - s->tail) % s->cap : 0; }
u32 queued(int id) { Stream* s = find(id); return s ? queuedOf(*s) : 0; }
void flush(int id) { if (Stream* s = find(id)) { s->flushTo = s->head; barrier(); s->flushReq = true; s->started = false; } }
void pause(int id, bool on) { if (Stream* s = find(id)) s->paused = on; }
bool paused(int id) { Stream* s = find(id); return s && s->paused; }

void setVolume(int id, int q16) { if (Stream* s = find(id)) s->vol = clampGain(q16); }
int volume(int id) { Stream* s = find(id); return s ? s->vol : 0; }
void setPan(int id, int pan) { if (Stream* s = find(id)) s->pan = pan < -100 ? -100 : pan > 100 ? 100 : pan; }
void setCategoryVolume(Category c, int q16) { if (c < CAT_COUNT) g_cat[c] = clampGain(q16); }
int categoryVolume(Category c) { return c < CAT_COUNT ? g_cat[c] : 0; }
void setMaster(int q16) { g_master = clampGain(q16); }
int master() { return g_master; }
void setDither(bool on) { g_dither = on; }
void duck(int levelQ16, u32 ms) {
    Guard g;
    g_duckLevel = clampGain(levelQ16 > UNITY ? UNITY : levelQ16);
    u32 frames = ms * (OUT_RATE / 1000);
    if (frames > g_duckLeft) g_duckLeft = frames;
}
int duckGain() { return g_duck; }

namespace { dsp::Processor g_dsp; }
void setDsp(const dsp::Params& p, const dsp::Biquad* coef) { g_dsp.set(p, coef); }

namespace {
struct Tap { i16* ring = nullptr; u32 cap = 0, pos = 0, have = 0; };
Tap g_taps[MAX_TAPS];

void feedTap(const i16* out, u32 n) {
    for (Tap& t : g_taps) {
        if (!t.ring) continue;
        for (u32 k = 0; k < n; ++k) {
            u32 w = (t.pos + t.have) % t.cap;
            t.ring[w * 2] = out[k * 2]; t.ring[w * 2 + 1] = out[k * 2 + 1];
            if (t.have < t.cap) ++t.have;
            else t.pos = (t.pos + 1) % t.cap;
        }
    }
}
}

bool tapOpen(i16* ring, u32 frames, int tap) {
    Guard g;
    if (g_taps[tap].ring || !ring || !frames) return false;
    g_taps[tap] = Tap{ ring, frames, 0, 0 };
    return true;
}
u32 tapReady(int tap) { Guard g; return g_taps[tap].have; }
u32 tapRead(i16* out, u32 max, int tap) {
    Guard g;
    Tap& t = g_taps[tap];
    u32 n = max < t.have ? max : t.have;
    for (u32 k = 0; k < n; ++k) {
        u32 r = (t.pos + k) % t.cap;
        out[k * 2] = t.ring[r * 2]; out[k * 2 + 1] = t.ring[r * 2 + 1];
    }
    if (n) t.pos = (t.pos + n) % t.cap;
    t.have -= n;
    return n;
}
void tapClose(int tap) { Guard g; g_taps[tap] = Tap{}; }

void render(i16* out, u32 frames) {
    Guard g;
    while (frames) {
        u32 n = frames < CHUNK ? frames : CHUNK;
        int target = g_duckLeft ? g_duckLevel : UNITY;
        if (g_duck < target) g_duck = g_duck + DUCK_STEP > target ? target : g_duck + DUCK_STEP;
        else if (g_duck > target) g_duck = g_duck - DUCK_STEP < target ? target : g_duck - DUCK_STEP;
        g_duckLeft = g_duckLeft > n ? g_duckLeft - n : 0;
        i32 acc[CHUNK * 2] = {};
        i32 pre[CHUNK] = {};
        for (Stream& s : g_s) if (s.used) addStream(s, acc, pre, n);
        g_dsp.process(acc, n);
        finish(acc, out, n);
        feedTap(out, n);
        for (u32 k = 0; k < n; ++k) {
            i32 v = pre[k];
            g_scope[g_scopePos] = (i16)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
            g_scopePos = (g_scopePos + 1) % SCOPE;
        }
        out += n * 2;
        frames -= n;
    }
}

int list(Info* out, int max) {
    Guard g;
    int n = 0;
    for (int i = 0; i < MAX_STREAMS && n < max; ++i) {
        const Stream& s = g_s[i];
        if (!s.used) continue;
        Info& o = out[n++];
        o = Info();
        o.id = makeId(i);
        copyName(o.name, s.name);
        o.cat = s.cat; o.rate = s.rate; o.channels = s.channels;
        o.queued = queuedOf(s); o.capacity = s.cap - 1;
        o.volume = s.vol; o.pan = s.pan; o.paused = s.paused; o.sample = s.sample;
        o.underruns = s.underruns; o.peak = s.peak;
    }
    return n;
}

void scope(i16* out, int n) {
    if (n > SCOPE) n = SCOPE;
    u32 p = (g_scopePos + SCOPE - (u32)n) % SCOPE;
    for (int i = 0; i < n; ++i) out[i] = g_scope[(p + (u32)i) % SCOPE];
}

u32 limited() { return g_limited; }
}
