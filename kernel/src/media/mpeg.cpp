// ЫвакОС - видео MPEG-1 (см. mpeg.hpp). Декодер чужой: kernel/third_party/pl_mpeg.
#include "mpeg.hpp"
#include "../audio/audio.hpp"
#include "../lib/new.hpp"
#include "../lib/klog.hpp"
#include <stddef.h>
#define PLM_NO_STDIO
#include "plmpeg.h"
#include "plmbridge.h"

namespace yvak::media::mpeg {
using namespace yvak;
using namespace yvak::ui;

namespace {
constexpr u64 CHUNK = 256 * 1024;   // сколько подливаем в буфер за раз
constexpr int ASAMP = PLM_AUDIO_SAMPLES_PER_FRAME;

bool endsWith(const char* s, const char* suf) {
    int n = 0, m = 0;
    while (s[n]) ++n;
    while (suf[m]) ++m;
    if (m > n) return false;
    for (int i = 0; i < m; ++i) {
        char a = s[n - m + i], b = suf[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (a != b) return false;
    }
    return true;
}

i16 clip(float v) {
    int s = (int)(v * 32767.0f);
    return (i16)(s > 32767 ? 32767 : s < -32768 ? -32768 : s);
}
}

bool isName(const char* name) {
    return name && (endsWith(name, ".mpg") || endsWith(name, ".mpeg") || endsWith(name, ".m1v"));
}

extern "C" long long yvak_plm_read(void* user, unsigned long long off, void* buf, unsigned long long len) {
    Source* src = static_cast<Source*>(user);
    i64 got = src->readAt(off, buf, len);
    return got > 0 ? (long long)got : 0;
}

void onVideo(void* plm, void* frame, void* user) {
    (void)plm;
    Movie* m = static_cast<Movie*>(user);
    plm_frame_t* f = static_cast<plm_frame_t*>(frame);
    if (!m->surf_.px) return;
    plm_frame_to_bgra(f, reinterpret_cast<u8*>(m->surf_.px), m->surf_.stride * 4);
    ++m->frames_;
    m->fresh_ = true;
}

void onAudio(void* plm, void* samples, void* user) {
    (void)plm;
    Movie* m = static_cast<Movie*>(user);
    plm_samples_t* s = static_cast<plm_samples_t*>(samples);
    if (!m->sound_) return;
    i16 in[ASAMP * 2];
    for (int i = 0; i < ASAMP * 2; ++i) in[i] = clip(s->interleaved[i]);
    if (m->rs_.passthrough()) { m->voice_.write(in, ASAMP); return; }
    i16 out[(ASAMP * 2 + 16) * 2];
    int n = m->rs_.process(in, ASAMP, out, ASAMP * 2 + 16);
    if (n > 0) m->voice_.write(out, (u32)n);
}

Movie::~Movie() {
    if (plm_) plm_destroy(static_cast<plm_t*>(plm_));
    delete bridge_;
    surf_.release();
    delete src_;
    if (sound_) voice_.close();
}

Movie* Movie::open(Source* src) {
    if (!src) return nullptr;
    Movie* m = new Movie();
    m->src_ = src;
    m->bridge_ = new yvak_plm_src{ src, 0, src->size() };
    plm_t* plm = yvak_plm_open(m->bridge_);
    if (!plm || !plm_has_headers(plm)) {
        if (plm) plm_destroy(plm);
        delete m;
        return nullptr;
    }
    m->plm_ = plm;
    m->w_ = plm_get_width(plm);
    m->h_ = plm_get_height(plm);
    if (m->w_ <= 0 || m->h_ <= 0 || !m->surf_.alloc(m->w_, m->h_)) { delete m; return nullptr; }
    m->surf_.clear(0xFF000000);

    int rate = plm_get_samplerate(plm);
    m->sound_ = rate > 0 && !quietOpen() && m->voice_.open("Видео");
    if (m->sound_) { m->rs_.reset((u32)rate); m->voice_.pause(false); }
    plm_set_audio_enabled(plm, m->sound_ ? 1 : 0);
    plm_set_video_decode_callback(plm, (plm_video_decode_callback)onVideo, m);
    plm_set_audio_decode_callback(plm, (plm_audio_decode_callback)onAudio, m);
    plm_set_loop(plm, 0);
    klog::f("видео: %dx%d, %d кадров в секунду x1000, звук %d\n",
            m->w_, m->h_, (int)(plm_get_framerate(plm) * 1000.0), rate);
    return m;
}

u64 Movie::durationMs() const {
    double d = plm_get_duration(static_cast<plm_t*>(plm_));
    return d > 0 ? (u64)(d * 1000.0) : 0;
}

u64 Movie::posMs() const {
    double t = plm_get_time(static_cast<plm_t*>(plm_));
    return t > 0 ? (u64)(t * 1000.0) : 0;
}

void Movie::pause(bool p) {
    if (paused_ == p) return;
    paused_ = p;
    if (sound_) voice_.pause(p);
    last_ = 0;
}

bool Movie::seekMs(u64 ms) {
    plm_t* plm = static_cast<plm_t*>(plm_);
    if (sound_) voice_.flush();
    bool ok = plm_seek(plm, (double)ms / 1000.0, 0) != 0;
    if (ok) { ended_ = false; fresh_ = true; last_ = 0; }
    return ok;
}

bool Movie::pump(u64 nowMs) {
    // Кадр после перемотки показать сразу, даже на паузе.
    if (!plm_ || ended_ || paused_) { last_ = nowMs; bool f = fresh_; fresh_ = false; return f; }
    plm_t* plm = static_cast<plm_t*>(plm_);
    if (!last_) { last_ = nowMs; bool f = fresh_; fresh_ = false; return f; }
    u64 dt = nowMs - last_;
    last_ = nowMs;
    // После долгой паузы не догоняем рывком: лучше потерять время, чем звук.
    if (dt > 250) dt = 250;
    fresh_ = false;
    // Звук впереди картинки: пока в кольце есть запас, кадры не торопим.
    if (sound_ && voice_.space() < (u32)rs_.outFor(ASAMP)) return false;
    plm_decode(plm, (double)dt / 1000.0);
    if (plm_has_ended(plm)) ended_ = true;
    return fresh_;
}
}
