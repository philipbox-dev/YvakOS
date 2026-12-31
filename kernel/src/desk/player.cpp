// ЫвакОС - движок проигрывания. См. player.hpp.
#include "../ui/locale.hpp"
#include "player.hpp"
#include "../audio/audio.hpp"
#include "../media/media.hpp"
#include "../media/resample.hpp"
#include "../cpu/pit.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"

namespace yvak::desk::player {
using namespace yvak;

namespace {
constexpr int CHUNK = 1152;

struct Track {
    fs::Node* node = nullptr;
    media::Source* src = nullptr;
    media::Decoder* dec = nullptr;
    u64 startAt = 0;
    u64 baseMs = 0;
    bool eof = false;
    char fmt[64];
};

Track g_cur, g_pend;
Track* g_dec = nullptr;
fs::Node* g_next = nullptr;
Step g_step = nullptr;
struct { fs::Node* node; u64 ms; Step step; } g_held = {};
bool g_active = false, g_ended = false, g_finished = false;
int g_speed = 100;
u64 g_written = 0;
int g_gen = 0;
char g_err[96] = "";

media::Resampler g_rs;
i16 g_in[CHUNK * 2];
i16 g_out[(CHUNK * 8 + 8) * 2];
int g_outN = 0, g_outPos = 0;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

void closeTrack(Track& t) {
    delete t.dec; delete t.src;
    t = Track();
}

void describe(Track& t) {
    char* o = t.fmt; int k = 0;
    auto put = [&](const char* s) { s = ui::locale::part(s); while (*s && k < 62) o[k++] = *s++; };
    auto num = [&](u32 v) { char b[12]; int n = 0; do { b[n++] = (char)('0' + v % 10); v /= 10; } while (v); while (n && k < 62) o[k++] = b[--n]; };
    put(t.dec->format);
    if (t.dec->kbps) { put(" · "); num(t.dec->kbps); put(" кбит/с"); }
    put(" · "); num(t.dec->rate / 1000);
    if (t.dec->rate % 1000) { put(","); num((t.dec->rate % 1000) / 100); }
    put(" кГц");
    o[k] = 0;
}

bool openTrack(Track& t, fs::Node* f) {
    closeTrack(t);
    if (!f || f->isDir || fs::gone(f)) { scopy(g_err, "Файл недоступен", sizeof(g_err)); return false; }
    t.src = media::fsrc::openNode(f);
    t.dec = t.src ? media::open(t.src, f->name) : nullptr;
    if (!t.dec || !t.dec->rate) {
        closeTrack(t);
        scopy(g_err, "Формат не поддерживается или файл повреждён", sizeof(g_err));
        return false;
    }
    t.node = f;
    describe(t);
    return true;
}

u64 heard() {
    u32 q = audio::streamQueued();
    return g_written > q ? g_written - q : 0;
}

void startDecoding(Track& t) {
    g_dec = &t;
    g_rs.reset((u32)((u64)t.dec->rate * (u64)g_speed / 100));
    g_outN = g_outPos = 0;
}
}

bool play(fs::Node* f) {
    if (!audio::streamOpen()) { scopy(g_err, "Нет памяти под звук", sizeof(g_err)); return false; }
    closeTrack(g_pend);
    g_dec = nullptr;
    g_next = nullptr; g_step = nullptr;
    if (!openTrack(g_cur, f)) { g_active = false; ++g_gen; return false; }
    audio::streamFlush();
    g_written = 0;
    g_cur.startAt = 0; g_cur.baseMs = 0;
    startDecoding(g_cur);
    g_active = true; g_ended = false; g_finished = false;
    audio::streamPause(false);
    g_err[0] = 0;
    ++g_gen;
    return true;
}

void setNext(fs::Node* f) {
    if (f == g_next) return;
    g_next = f;

    if (g_pend.dec && g_pend.node != f && g_cur.dec) seekMs(posMs());
}

void stop() {
    closeTrack(g_pend);
    closeTrack(g_cur);
    g_dec = nullptr;
    audio::streamFlush();
    audio::streamPause(false);
    g_written = 0;
    g_active = false;
    ++g_gen;
}

void setStep(Step s) { g_step = s; }
Step stepper() { return g_step; }
bool step(int dir) { if (!g_step) return false; g_step(dir); return true; }

void hold() { g_held = {}; if (g_active && !paused()) g_held = { g_cur.node, posMs(), g_step }; }

bool resume() {
    const auto h = g_held;
    g_held = {};
    if (!h.node || fs::gone(h.node)) return false;
    g_speed = 100;                               // скорость была у голосового
    if (!play(h.node)) return false;
    g_step = h.step;
    seekMs(h.ms);
    return true;
}

void pause(bool p) { if (g_active) { audio::streamPause(p); ++g_gen; } }
bool paused() { return g_active && audio::streamPaused(); }
bool active() { return g_active; }
bool takeFinished() { bool f = g_finished; g_finished = false; return f; }
int  speed() { return g_speed; }
fs::Node* current() { return g_active ? g_cur.node : nullptr; }
int gen() { return g_gen; }
const char* lastError() { return g_err; }
const char* format() { return g_active && g_cur.dec ? g_cur.fmt : ""; }

u64 durMs() {
    if (!g_active || !g_cur.dec || !g_cur.dec->rate) return 0;
    return g_cur.dec->totalFrames * 1000 / g_cur.dec->rate;
}

u64 posMs() {
    if (!g_active) return 0;
    u64 h = heard();
    u64 ms = g_cur.baseMs + (h > g_cur.startAt ? (h - g_cur.startAt) * 1000 * (u64)g_speed / 100 / audio::RATE : 0);
    u64 d = durMs();
    return d && ms > d ? d : ms;
}

void setSpeed(int percent) {
    u64 at = posMs();
    g_speed = percent;
    if (g_active) seekMs(at);
}

bool seekMs(u64 ms) {
    if (!g_active || !g_cur.dec) return false;
    closeTrack(g_pend);
    u64 frame = ms * g_cur.dec->rate / 1000;
    if (g_cur.dec->totalFrames && frame >= g_cur.dec->totalFrames) frame = g_cur.dec->totalFrames - 1;
    if (!g_cur.dec->seek(frame)) return false;
    audio::streamFlush();
    g_written = 0;
    g_cur.startAt = 0;
    g_cur.baseMs = frame * 1000 / g_cur.dec->rate;
    g_cur.eof = false;
    startDecoding(g_cur);
    g_ended = false;
    ++g_gen;
    return true;
}

void pump() {
    if (!g_active) return;

    if (g_cur.node && fs::gone(g_cur.node)) { scopy(g_err, "Накопитель отключён", sizeof(g_err)); stop(); return; }

    if (g_pend.dec && heard() >= g_pend.startAt) {
        closeTrack(g_cur);
        g_cur = g_pend;
        g_pend = Track();
        if (g_dec == &g_pend) g_dec = &g_cur;
        ++g_gen;
    }

    if (!g_dec && audio::streamQueued() == 0 && !g_ended) {
        g_ended = true;
        g_finished = true;
        g_active = false;
        closeTrack(g_cur);
        ++g_gen;
        return;
    }
    if (!g_dec) return;

    u32 hz = pit::hz() ? pit::hz() : 1000;
    u64 t0 = pit::ticks();
    u64 budget = hz * 6 / 1000 + 1;
    for (int guard = 0; guard < 64; ++guard) {
        if (g_outPos < g_outN) {
            u32 w = audio::streamWrite(g_out + g_outPos * 2, (u32)(g_outN - g_outPos));
            g_outPos += (int)w; g_written += w;
            if (g_outPos < g_outN) break;
        }
        if (pit::ticks() - t0 > budget) break;
        if (audio::streamSpace() < (u32)g_rs.outFor(CHUNK)) break;
        int n = g_dec->dec->decode(g_in, CHUNK);
        if (n <= 0) {
            g_dec->eof = true;
            g_dec = nullptr;
            if (g_next && !g_pend.dec && openTrack(g_pend, g_next)) {
                g_pend.startAt = g_written;
                g_pend.baseMs = 0;
                startDecoding(g_pend);
                continue;
            }
            break;
        }
        g_outN = g_rs.process(g_in, n, g_out, (int)(sizeof(g_out) / 4));
        g_outPos = 0;
    }
}
}
