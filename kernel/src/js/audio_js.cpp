// ЫвакОС - звук страниц браузера (см. audio_js.hpp). Граф считает web/webaudio, сюда
// приходят вызовы из prelude.js: узлы, параметры, разжатие звука, вывод в микшер.
// Всё зовётся из потока страницы, поэтому замков нет; у микшера один писатель.
#include "audio_js.hpp"
#include "../web/webaudio.hpp"
#include "../media/media.hpp"
#include "../audio/mixer.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"
#include "../lib/new.hpp"

namespace yvak::js::audio {
namespace {
namespace wa = yvak::webaudio;
namespace mixer = yvak::audio::mixer;

constexpr u32 OUT_RATE = mixer::OUT_RATE;
constexpr int MAX_CTX = 16;
constexpr int MAX_BUF = 4096;
constexpr int MAX_STREAM = 512;
constexpr u32 AHEAD_FRAMES = OUT_RATE / 8;          // держим в микшере около 125 мс
constexpr int PUMP_FRAMES = wa::BLOCK * 4;
constexpr u64 MAX_DECODE_FRAMES = 48000ull * 600;   // разжимаем целиком не больше 10 минут

class MemSource : public media::Source {
public:
    MemSource(const u8* d, u64 n) : d_(d), n_(n) {}
    i64 readAt(u64 off, void* buf, u64 len) override {
        if (off >= n_) return 0;
        if (len > n_ - off) len = n_ - off;
        memcpy(buf, d_ + off, len);
        return (i64)len;
    }
    u64 size() override { return n_; }
private:
    const u8* d_;
    u64 n_;
};

// Длинный звук <audio>: в памяти сжатый файл, разжимается по ходу игры.
class StreamFeed : public wa::Feed {
public:
    StreamFeed(u8* bytes, u64 len) : bytes_(bytes), src_(bytes, len) { dec_ = media::open(&src_, nullptr); }
    ~StreamFeed() override { delete dec_; heap::kfree(bytes_); }
    bool ok() const { return dec_ && dec_->rate; }
    u32 rate() const override { return dec_ ? dec_->rate : OUT_RATE; }
    int channels() const override { return dec_ && dec_->channels > 1 ? 2 : 1; }
    int read(i16* st, int frames) override { return dec_ ? dec_->decode(st, frames) : 0; }
    bool rewind(u64 frame) override { return dec_ && dec_->seek(frame); }
    double duration() const { return dec_ && dec_->rate && dec_->totalFrames ? (double)dec_->totalFrames / dec_->rate : 0; }
private:
    u8* bytes_;
    MemSource src_;
    media::Decoder* dec_ = nullptr;
};

struct Ctx { void* owner = nullptr; wa::Graph* g = nullptr; int mix = -1; bool suspended = false; };
struct Buf { void* owner = nullptr; wa::Pcm pcm; };
struct Strm { void* owner = nullptr; StreamFeed* f = nullptr; };

Ctx g_ctx[MAX_CTX];
Buf g_buf[MAX_BUF];
Strm g_strm[MAX_STREAM];

#define NATIVE(name) JSValue name(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv)
#define ARG(i) (argc > (i) ? argv[i] : JS_UNDEFINED)

void* ownerOf(JSContext* ctx) { return JS_GetContextOpaque(ctx); }
int argInt(JSContext* ctx, JSValueConst v) { int x = 0; JS_ToInt32(ctx, &x, v); return x; }
double argNum(JSContext* ctx, JSValueConst v) { double x = 0; JS_ToFloat64(ctx, &x, v); return x; }

Ctx* ctxOf(JSContext* ctx, JSValueConst v) {
    int i = argInt(ctx, v);
    if (i < 0 || i >= MAX_CTX || !g_ctx[i].g || g_ctx[i].owner != ownerOf(ctx)) return nullptr;
    return &g_ctx[i];
}
Buf* bufOf(JSContext* ctx, JSValueConst v) {
    int i = argInt(ctx, v);
    if (i < 0 || i >= MAX_BUF || !g_buf[i].pcm.data || g_buf[i].owner != ownerOf(ctx)) return nullptr;
    return &g_buf[i];
}
Strm* strmOf(JSContext* ctx, JSValueConst v) {
    int i = argInt(ctx, v);
    if (i < 0 || i >= MAX_STREAM || !g_strm[i].f || g_strm[i].owner != ownerOf(ctx)) return nullptr;
    return &g_strm[i];
}

int newBuf(void* owner, u32 rate, int ch, u32 frames, i16* data) {
    for (int i = 0; i < MAX_BUF; ++i) {
        if (g_buf[i].pcm.data) continue;
        g_buf[i].owner = owner;
        g_buf[i].pcm = wa::Pcm{ rate, ch, frames, data };
        return i;
    }
    return -1;
}

void dropBuf(Buf& b) {
    for (Ctx& c : g_ctx) if (c.g && c.owner == b.owner) wa::forgetPcm(c.g, &b.pcm);
    heap::kfree(b.pcm.data);
    b = Buf{};
}
void dropStream(Strm& s) {
    for (Ctx& c : g_ctx) if (c.g && c.owner == s.owner) wa::forgetFeed(c.g, s.f);
    delete s.f;
    s = Strm{};
}
void dropCtx(Ctx& c) {
    if (c.mix >= 0) mixer::close(c.mix);
    wa::destroy(c.g);
    c = Ctx{};
}

JSValue newArray(JSContext* ctx, const double* v, int n) {
    JSValue a = JS_NewArray(ctx);
    for (int i = 0; i < n; ++i) JS_SetPropertyUint32(ctx, a, (u32)i, JS_NewFloat64(ctx, v[i]));
    return a;
}

// ---- контекст ----
NATIVE(waNew) {
    void* own = ownerOf(ctx);
    for (int i = 0; i < MAX_CTX; ++i) {
        if (g_ctx[i].g) continue;
        wa::Graph* g = wa::create(OUT_RATE);
        if (!g) return JS_NewInt32(ctx, -1);
        int mix = mixer::open("страница", OUT_RATE, 2, mixer::CAT_MUSIC, OUT_RATE / 2);
        if (mix < 0) { wa::destroy(g); return JS_NewInt32(ctx, -1); }
        g_ctx[i].owner = own; g_ctx[i].g = g; g_ctx[i].mix = mix; g_ctx[i].suspended = false;
        return JS_NewInt32(ctx, i);
    }
    klog::f("web audio: контекстов больше %d\n", MAX_CTX);
    return JS_NewInt32(ctx, -1);
}
NATIVE(waClose) { if (Ctx* c = ctxOf(ctx, ARG(0))) dropCtx(*c); return JS_UNDEFINED; }
NATIVE(waSuspend) {
    Ctx* c = ctxOf(ctx, ARG(0));
    if (!c) return JS_UNDEFINED;
    c->suspended = JS_ToBool(ctx, ARG(1));
    mixer::pause(c->mix, c->suspended);
    return JS_UNDEFINED;
}
NATIVE(waTime) { Ctx* c = ctxOf(ctx, ARG(0)); return JS_NewFloat64(ctx, c ? wa::now(c->g) : 0); }

// Досчитать звук в микшер с запасом и вернуть закончившиеся источники.
NATIVE(waPump) {
    Ctx* c = ctxOf(ctx, ARG(0));
    if (!c) return JS_NewArray(ctx);
    if (!c->suspended) {
        static float fl[PUMP_FRAMES * 2];
        static i16 pcm[PUMP_FRAMES * 2];
        for (int guard = 0; guard < 64; ++guard) {
            if (mixer::queued(c->mix) >= AHEAD_FRAMES || mixer::space(c->mix) < (u32)PUMP_FRAMES) break;
            wa::render(c->g, fl, PUMP_FRAMES);
            for (int i = 0; i < PUMP_FRAMES * 2; ++i) {
                float v = fl[i] * 32767.0f;
                pcm[i] = (i16)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : (int)v);
            }
            mixer::write(c->mix, pcm, PUMP_FRAMES);
        }
    }
    int ids[64];
    int n = wa::takeEnded(c->g, ids, 64);
    JSValue a = JS_NewArray(ctx);
    for (int i = 0; i < n; ++i) JS_SetPropertyUint32(ctx, a, (u32)i, JS_NewInt32(ctx, ids[i]));
    return a;
}

// ---- узлы ----
NATIVE(waNode) { Ctx* c = ctxOf(ctx, ARG(0)); return JS_NewInt32(ctx, c ? wa::node(c->g, argInt(ctx, ARG(1))) : -1); }
NATIVE(waConnect) { if (Ctx* c = ctxOf(ctx, ARG(0))) wa::connect(c->g, argInt(ctx, ARG(1)), argInt(ctx, ARG(2))); return JS_UNDEFINED; }
NATIVE(waDisconnect) { if (Ctx* c = ctxOf(ctx, ARG(0))) wa::disconnect(c->g, argInt(ctx, ARG(1)), argInt(ctx, ARG(2))); return JS_UNDEFINED; }
NATIVE(waRelease) { if (Ctx* c = ctxOf(ctx, ARG(0))) wa::release(c->g, argInt(ctx, ARG(1))); return JS_UNDEFINED; }
NATIVE(waParam) {
    if (Ctx* c = ctxOf(ctx, ARG(0)))
        wa::param(c->g, argInt(ctx, ARG(1)), argInt(ctx, ARG(2)), argInt(ctx, ARG(3)),
                  argNum(ctx, ARG(4)), argNum(ctx, ARG(5)), argNum(ctx, ARG(6)));
    return JS_UNDEFINED;
}
NATIVE(waParamGet) {
    Ctx* c = ctxOf(ctx, ARG(0));
    return JS_NewFloat64(ctx, c ? wa::paramValue(c->g, argInt(ctx, ARG(1)), argInt(ctx, ARG(2))) : 0);
}
NATIVE(waSet) { if (Ctx* c = ctxOf(ctx, ARG(0))) wa::set(c->g, argInt(ctx, ARG(1)), argInt(ctx, ARG(2)), argNum(ctx, ARG(3))); return JS_UNDEFINED; }
NATIVE(waSetBuffer) {
    Ctx* c = ctxOf(ctx, ARG(0));
    if (!c) return JS_UNDEFINED;
    Buf* b = bufOf(ctx, ARG(2));
    wa::setPcm(c->g, argInt(ctx, ARG(1)), b ? &b->pcm : nullptr);
    return JS_UNDEFINED;
}
NATIVE(waSetStream) {
    Ctx* c = ctxOf(ctx, ARG(0));
    if (!c) return JS_UNDEFINED;
    Strm* s = strmOf(ctx, ARG(2));
    wa::setFeed(c->g, argInt(ctx, ARG(1)), s ? s->f : nullptr);
    return JS_UNDEFINED;
}
NATIVE(waStart) {
    if (Ctx* c = ctxOf(ctx, ARG(0)))
        wa::start(c->g, argInt(ctx, ARG(1)), argNum(ctx, ARG(2)), argNum(ctx, ARG(3)), JS_IsUndefined(ARG(4)) ? -1 : argNum(ctx, ARG(4)));
    return JS_UNDEFINED;
}
NATIVE(waStop) { if (Ctx* c = ctxOf(ctx, ARG(0))) wa::stop(c->g, argInt(ctx, ARG(1)), argNum(ctx, ARG(2))); return JS_UNDEFINED; }
NATIVE(waPos) { Ctx* c = ctxOf(ctx, ARG(0)); return JS_NewFloat64(ctx, c ? wa::position(c->g, argInt(ctx, ARG(1))) : 0); }

// ---- буферы ----
// decodeAudioData: файл целиком в отсчёты. [id, частота, каналов, кадров] или null.
NATIVE(waDecode) {
    size_t n = 0;
    u8* p = JS_GetArrayBuffer(ctx, &n, ARG(0));
    if (!p || n < 16) { JS_FreeValue(ctx, JS_GetException(ctx)); return JS_NULL; }
    MemSource src(p, n);
    media::Decoder* dec = media::open(&src, nullptr);
    if (!dec || !dec->rate) { delete dec; return JS_NULL; }
    int ch = dec->channels > 1 ? 2 : 1;
    u64 cap = dec->totalFrames ? dec->totalFrames + 4096 : (u64)dec->rate * 10;
    if (cap > MAX_DECODE_FRAMES) cap = MAX_DECODE_FRAMES;
    i16* out = static_cast<i16*>(heap::kmalloc(cap * ch * sizeof(i16)));
    static i16 tmp[4096 * 2];
    u64 frames = 0;
    while (out) {
        int got = dec->decode(tmp, 4096);
        if (got <= 0) break;
        if (frames + (u64)got > cap) {
            if (cap >= MAX_DECODE_FRAMES) break;
            u64 nc = cap * 2 > MAX_DECODE_FRAMES ? MAX_DECODE_FRAMES : cap * 2;
            i16* bigger = static_cast<i16*>(heap::kmalloc(nc * ch * sizeof(i16)));
            if (!bigger) break;
            memcpy(bigger, out, frames * ch * sizeof(i16));
            heap::kfree(out);
            out = bigger; cap = nc;
            if (frames + (u64)got > cap) got = (int)(cap - frames);
        }
        for (int i = 0; i < got; ++i) {
            out[(frames + i) * ch] = tmp[i * 2];
            if (ch > 1) out[(frames + i) * ch + 1] = tmp[i * 2 + 1];
        }
        frames += (u64)got;
    }
    u32 rate = dec->rate;
    delete dec;
    if (!out || !frames) { if (out) heap::kfree(out); return JS_NULL; }
    int id = newBuf(ownerOf(ctx), rate, ch, (u32)frames, out);
    if (id < 0) { heap::kfree(out); return JS_NULL; }
    double r[4] = { (double)id, (double)rate, (double)ch, (double)frames };
    return newArray(ctx, r, 4);
}
// createBuffer: пустой буфер (тишина) под отсчёты из JS.
NATIVE(waBufNew) {
    int ch = argInt(ctx, ARG(0)), frames = argInt(ctx, ARG(1)), rate = argInt(ctx, ARG(2));
    if (ch < 1) ch = 1;
    if (ch > 2) ch = 2;
    if (frames < 1 || (u64)frames > MAX_DECODE_FRAMES || rate < 3000 || rate > 192000) return JS_NewInt32(ctx, -1);
    i16* d = static_cast<i16*>(heap::kmalloc((u64)frames * ch * sizeof(i16)));
    if (!d) return JS_NewInt32(ctx, -1);
    memset(d, 0, (u64)frames * ch * sizeof(i16));
    int id = newBuf(ownerOf(ctx), (u32)rate, ch, (u32)frames, d);
    if (id < 0) heap::kfree(d);
    return JS_NewInt32(ctx, id);
}
// Канал буфера из Float32Array (getChannelData правили в JS).
NATIVE(waBufSet) {
    Buf* b = bufOf(ctx, ARG(0));
    int c = argInt(ctx, ARG(1));
    size_t off = 0, len = 0, per = 0;
    JSValue ab = JS_GetTypedArrayBuffer(ctx, ARG(2), &off, &len, &per);
    if (JS_IsException(ab)) { JS_FreeValue(ctx, JS_GetException(ctx)); return JS_UNDEFINED; }
    size_t n = 0;
    u8* p = JS_GetArrayBuffer(ctx, &n, ab);
    JS_FreeValue(ctx, ab);
    if (!b || !p || per != 4 || c < 0 || c >= b->pcm.channels) return JS_UNDEFINED;
    const float* f = reinterpret_cast<const float*>(p + off);
    u64 cnt = len / 4 < b->pcm.frames ? len / 4 : b->pcm.frames;
    for (u64 i = 0; i < cnt; ++i) {
        float v = f[i] * 32767.0f;
        b->pcm.data[i * b->pcm.channels + c] = (i16)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : (int)v);
    }
    return JS_UNDEFINED;
}
// Канал буфера в float (ArrayBuffer под Float32Array).
NATIVE(waBufGet) {
    Buf* b = bufOf(ctx, ARG(0));
    int c = argInt(ctx, ARG(1));
    if (!b || c < 0 || c >= b->pcm.channels) return JS_NULL;
    u64 n = b->pcm.frames;
    float* f = static_cast<float*>(heap::kmalloc(n * 4 + 4));
    if (!f) return JS_NULL;
    for (u64 i = 0; i < n; ++i) f[i] = b->pcm.data[i * b->pcm.channels + c] / 32768.0f;
    JSValue r = JS_NewArrayBufferCopy(ctx, reinterpret_cast<const u8*>(f), n * 4);
    heap::kfree(f);
    return r;
}
NATIVE(waBufFree) { if (Buf* b = bufOf(ctx, ARG(0))) dropBuf(*b); return JS_UNDEFINED; }

// ---- потоки <audio> ----
// [id, длительность, частота, каналов] или null.
NATIVE(waStream) {
    size_t n = 0;
    u8* p = JS_GetArrayBuffer(ctx, &n, ARG(0));
    if (!p || n < 16) { JS_FreeValue(ctx, JS_GetException(ctx)); return JS_NULL; }
    int slot = -1;
    for (int i = 0; i < MAX_STREAM && slot < 0; ++i) if (!g_strm[i].f) slot = i;
    if (slot < 0) { klog::f("web audio: потоков больше %d\n", MAX_STREAM); return JS_NULL; }
    u8* copy = static_cast<u8*>(heap::kmalloc(n));
    if (!copy) return JS_NULL;
    memcpy(copy, p, n);
    StreamFeed* f = new StreamFeed(copy, n);
    if (!f->ok()) { delete f; return JS_NULL; }
    g_strm[slot].owner = ownerOf(ctx);
    g_strm[slot].f = f;
    double r[4] = { (double)slot, f->duration(), (double)f->rate(), (double)f->channels() };
    return newArray(ctx, r, 4);
}
NATIVE(waStreamFree) { if (Strm* s = strmOf(ctx, ARG(0))) dropStream(*s); return JS_UNDEFINED; }

const JSCFunctionListEntry API[] = {
    JS_CFUNC_DEF("waNew", 0, waNew), JS_CFUNC_DEF("waClose", 1, waClose), JS_CFUNC_DEF("waSuspend", 2, waSuspend),
    JS_CFUNC_DEF("waTime", 1, waTime), JS_CFUNC_DEF("waPump", 1, waPump),
    JS_CFUNC_DEF("waNode", 2, waNode), JS_CFUNC_DEF("waConnect", 3, waConnect), JS_CFUNC_DEF("waDisconnect", 3, waDisconnect),
    JS_CFUNC_DEF("waRelease", 2, waRelease), JS_CFUNC_DEF("waParam", 7, waParam), JS_CFUNC_DEF("waParamGet", 3, waParamGet),
    JS_CFUNC_DEF("waSet", 4, waSet), JS_CFUNC_DEF("waSetBuffer", 3, waSetBuffer), JS_CFUNC_DEF("waSetStream", 3, waSetStream),
    JS_CFUNC_DEF("waStart", 5, waStart), JS_CFUNC_DEF("waStop", 3, waStop), JS_CFUNC_DEF("waPos", 2, waPos),
    JS_CFUNC_DEF("waDecode", 1, waDecode), JS_CFUNC_DEF("waBufNew", 3, waBufNew), JS_CFUNC_DEF("waBufSet", 3, waBufSet),
    JS_CFUNC_DEF("waBufGet", 2, waBufGet), JS_CFUNC_DEF("waBufFree", 1, waBufFree),
    JS_CFUNC_DEF("waStream", 1, waStream), JS_CFUNC_DEF("waStreamFree", 1, waStreamFree),
};
}  // namespace

void addApi(JSContext* ctx, JSValue api) {
    JS_SetPropertyFunctionList(ctx, api, API, sizeof(API) / sizeof(API[0]));
}

void freeOwner(void* owner) {
    for (Ctx& c : g_ctx) if (c.g && c.owner == owner) dropCtx(c);
    for (Buf& b : g_buf) if (b.pcm.data && b.owner == owner) { heap::kfree(b.pcm.data); b = Buf{}; }
    for (Strm& s : g_strm) if (s.f && s.owner == owner) { delete s.f; s = Strm{}; }
}
}
