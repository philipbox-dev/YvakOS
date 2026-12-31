// ЫвакОС - реализация звуковой подсистемы (см. audio.hpp).
#include "edition.hpp"
#include "audio.hpp"
#include "gain.hpp"
#include "mixer.hpp"
#include "fxsound.hpp"
#include "../fs/paths.hpp"
#include "../drivers/hda.hpp"
#include "../drivers/xhci.hpp"
#include "../drivers/speaker.hpp"
#include "../mem/heap.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/string.h"
#include "../cpu/pit.hpp"

namespace yvak::audio {
using namespace yvak;

namespace {

struct Sound {
    const i16* data = nullptr;
    u32 frames = 0;
    void* owned = nullptr;
    bool fromFile = false;
};
Sound g_snd[SND_COUNT];

int  g_volume = 70;
bool g_muted = false;
bool g_ready = false;

const char* kFiles[SND_COUNT] = {
    "старт.ykw", "вход.ykw", "клик.ykw", "окно-открыть.ykw", "окно-закрыть.ykw",
    "ошибка.ykw", "готово.ykw", "уведомление.ykw", "выключение.ykw",
    "внимание.ykw", "устройство.ykw", "устройство-ушло.ykw", "корзина.ykw", "снимок.ykw",
    "стекло.ykw", "вода.ykw", "огонь.ykw", "взрыв.ykw",
};

// Имена из темы freedesktop. Щелчка и окон там нет: KDE их тоже не озвучивает, остаются свои.
const char* kFreedesktop[SND_COUNT] = {
    "service-login.ykw", "service-login.ykw", nullptr, nullptr, nullptr,
    "dialog-warning.ykw", "complete.ykw", "message-new-instant.ykw", "service-logout.ykw",
    "dialog-warning.ykw", "device-added.ykw", "device-removed.ykw", "trash-empty.ykw", "camera-shutter.ykw",
    nullptr, nullptr, nullptr, nullptr,
};
constexpr const char* FREEDESKTOP_DIR = "/usr/share/sounds/freedesktop";
// Первая тема ЫвакОС (tools/mksounds.py): у части событий файлов нет, они синтезируются.
constexpr const char* LEGACY_DIR = "/usr/share/sounds/yvak-legacy";
int g_theme = THEME_YVAK;
bool g_ducking = true;
constexpr int DUCK_PERCENT = 30;          // музыка на время уведомления
bool g_eventsOn = true;

const i16 kSinQ[65] = {
       0,  100,  201,  301,  401,  501,  601,  700,  799,  897,
     995, 1092, 1189, 1285, 1380, 1474, 1567, 1660, 1751, 1842,
    1931, 2019, 2106, 2191, 2276, 2359, 2440, 2520, 2598, 2675,
    2751, 2824, 2896, 2967, 3035, 3102, 3166, 3229, 3290, 3349,
    3406, 3461, 3513, 3564, 3612, 3659, 3703, 3745, 3784, 3822,
    3857, 3889, 3920, 3948, 3973, 3996, 4017, 4035, 4051, 4064,
    4075, 4084, 4090, 4094, 4096
};

i32 sinFixed(u32 phase) {
    u32 q = (phase >> 14) & 3;
    u32 idx = (phase >> 8) & 0x3F;
    i32 v;
    switch (q) {
        case 0: v =  kSinQ[idx];      break;
        case 1: v =  kSinQ[64 - idx]; break;
        case 2: v = -kSinQ[idx];      break;
        default: v = -kSinQ[64 - idx]; break;
    }
    return v;
}

struct Partial {
    u32 fromHz, toHz;
    u32 startMs, lenMs;
    u16 amp;
};

bool render(Sound& s, const Partial* parts, int n, u32 totalMs) {
    u32 frames = RATE * totalMs / 1000;
    if (!frames) return false;
    i16* buf = static_cast<i16*>(heap::kmalloc((u64)frames * CHANNELS * sizeof(i16)));
    if (!buf) return false;
    memset(buf, 0, (u64)frames * CHANNELS * sizeof(i16));

    for (int p = 0; p < n; ++p) {
        const Partial& pt = parts[p];
        u32 f0 = RATE * pt.startMs / 1000;
        u32 fl = RATE * pt.lenMs / 1000;
        if (f0 >= frames) continue;
        if (f0 + fl > frames) fl = frames - f0;
        if (!fl) continue;

        u32 phase = 0;
        for (u32 i = 0; i < fl; ++i) {
            u32 hz = pt.fromHz + (u32)(((i64)pt.toHz - (i64)pt.fromHz) * (i64)i / (i64)fl);
            phase += (u32)(((u64)hz << 16) / RATE);

            u32 att = fl / 16; if (!att) att = 1;
            i32 env = (i < att) ? (i32)(1000 * i / att)
                                : (i32)(1000 - (i32)(1000 * (i - att) / (fl - att + 1)));
            if (env < 0) env = 0;

            i32 v = sinFixed(phase) * (i32)pt.amp / 1000 * env / 1000;
            v = v * 7;
            u32 o = (f0 + i) * CHANNELS;
            i32 l = buf[o] + v, r = buf[o + 1] + v;
            if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
            if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
            buf[o] = (i16)l; buf[o + 1] = (i16)r;
        }
    }
    s.data = buf; s.frames = frames; s.owned = buf; s.fromFile = false;
    return true;
}

// Звуки эффектов закрытия: шум и звон, а не набор тонов, поэтому свой синтез.
void renderFx() {
    const Event ev[fxsound::KIND_COUNT] = { SND_FX_GLASS, SND_FX_WATER, SND_FX_FIRE, SND_FX_BOOM };
    for (int k = 0; k < fxsound::KIND_COUNT; ++k) {
        u32 n = fxsound::frames(k);
        i16* buf = static_cast<i16*>(heap::kmalloc((u64)n * CHANNELS * sizeof(i16)));
        i32* acc = static_cast<i32*>(heap::kmalloc((u64)n * CHANNELS * sizeof(i32)));
        if (buf && acc && fxsound::render(k, buf, acc, 0x5EED0000u + (u32)k)) {
            Sound& s = g_snd[ev[k]];
            s.data = buf; s.frames = n; s.owned = buf; s.fromFile = false;
            buf = nullptr;
        }
        if (buf) heap::kfree(buf);
        if (acc) heap::kfree(acc);
    }
}

void renderEdition(bool zen) {
    static_assert(edition::EVENTS == SND_SHOT + 1 && edition::RATE == (int)RATE);
    for (int i = 0; i < edition::EVENTS; ++i) {
        const edition::Score& score = (zen ? edition::ZEN : edition::AURORA)[i];
        u32 n = edition::frames(score);
        i16* buf = static_cast<i16*>(heap::kmalloc((u64)n * CHANNELS * sizeof(i16)));
        float* acc = static_cast<float*>(heap::kmalloc((u64)n * CHANNELS * sizeof(float)));
        if (buf && acc) {
            edition::synthesize(score, zen, acc, buf);
            Sound& s = g_snd[i];
            s.data = buf; s.frames = n; s.owned = buf; s.fromFile = false;
            buf = nullptr;
        }
        if (buf) heap::kfree(buf);
        if (acc) heap::kfree(acc);
    }
}

void synthesizeDefaults() {
    if (g_theme == THEME_ZEN || g_theme == THEME_AURORA) {
        renderEdition(g_theme == THEME_ZEN);
        renderFx();
        return;
    }
    { const Partial p[] = { {392,392,0,220,900}, {523,523,150,260,900}, {659,659,300,420,900} };
      render(g_snd[SND_START], p, 3, 760); }

    { const Partial p[] = { {523,523,0,140,900}, {784,784,110,300,850} };
      render(g_snd[SND_LOGIN], p, 2, 440); }

    { const Partial p[] = { {1800,1200,0,35,600} };
      render(g_snd[SND_CLICK], p, 1, 40); }

    { const Partial p[] = { {500,900,0,90,700} };
      render(g_snd[SND_WIN_OPEN], p, 1, 100); }
    { const Partial p[] = { {900,500,0,90,700} };
      render(g_snd[SND_WIN_CLOSE], p, 1, 100); }

    { const Partial p[] = { {330,330,0,140,1000}, {247,247,120,300,1000} };
      render(g_snd[SND_ERROR], p, 2, 430); }

    { const Partial p[] = { {587,587,0,110,850}, {880,880,90,220,850} };
      render(g_snd[SND_DONE], p, 2, 320); }

    { const Partial p[] = { {880,880,0,90,800}, {880,880,140,140,800} };
      render(g_snd[SND_NOTIFY], p, 2, 300); }

    { const Partial p[] = { {659,392,0,420,900}, {330,196,300,500,700} };
      render(g_snd[SND_SHUTDOWN], p, 2, 820); }

    { const Partial p[] = { {440,440,0,120,850}, {440,440,170,120,850} };
      render(g_snd[SND_WARN], p, 2, 320); }
    { const Partial p[] = { {523,523,0,90,700}, {784,784,80,140,700} };
      render(g_snd[SND_DEVICE_IN], p, 2, 240); }
    { const Partial p[] = { {784,784,0,90,700}, {523,523,80,140,700} };
      render(g_snd[SND_DEVICE_OUT], p, 2, 240); }
    { const Partial p[] = { {600,200,0,260,700} };
      render(g_snd[SND_TRASH], p, 1, 280); }
    { const Partial p[] = { {2400,1600,0,30,700}, {1800,1200,60,40,600} };
      render(g_snd[SND_SHOT], p, 2, 120); }
    renderFx();
}

struct __attribute__((packed)) YkwHeader {
    u8  magic[4];
    u32 frames;
    u32 rate;
    u16 channels;
    u16 reserved;
};

void loadOne(Sound& s, fs::Node* dir, const char* name) {
    if (!dir) return;
    fs::Node* f = fs::find(dir, name);
    if (!f || f->isDir || !f->data || f->size < sizeof(YkwHeader)) return;
    const auto* h = reinterpret_cast<const YkwHeader*>(f->data);
    if (h->magic[0] != 'Y' || h->magic[1] != 'K' || h->magic[2] != 'W' || h->magic[3] != '1') return;
    if (h->rate != RATE || h->channels != CHANNELS) return;
    u64 need = sizeof(YkwHeader) + (u64)h->frames * CHANNELS * sizeof(i16);
    if (need > f->size || h->frames == 0) return;

    if (s.owned) { heap::kfree(s.owned); s.owned = nullptr; }
    s.data = reinterpret_cast<const i16*>(f->data + sizeof(YkwHeader));
    s.frames = h->frames;
    s.fromFile = true;
}

constexpr u32 STREAM_FRAMES = RATE * 3;

// Поток плеера и видео: один на всю систему, как раньше, но теперь это клиент микшера.
int g_stream = -1;
int g_streamVol = 80;
int g_voices[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };   // каналы видео, у них та же громкость
u64 g_virtMs = 0;

// Без звуковой карты время всё равно идёт: микшер прокручивается вхолостую, чтобы
// плеер видел ход трека, а системные звуки заканчивались.
void virtualConsume() {
    u32 hz = pit::hz() ? pit::hz() : 1000;
    u64 now = pit::ticks() * 1000 / hz;
    if (!g_virtMs) { g_virtMs = now; return; }
    u64 dt = now - g_virtMs;
    if (dt > 500) dt = 500;
    u32 n = (u32)(dt * RATE / 1000);
    if (!n) return;
    g_virtMs += (u64)n * 1000 / RATE;
    static i16 scratch[256 * CHANNELS];
    while (n) {
        u32 k = n < 256 ? n : 256;
        mixer::render(scratch, k);
        n -= k;
    }
}

// Громкость в шкале микшера: те же кривые, что и раньше (gain.hpp), Q24 -> Q16.
void applyGains() {
    mixer::setMaster(g_muted ? 0 : (int)(masterGain(g_volume) >> (GAIN_SHIFT - 16)));
    int vol = g_streamVol * g_streamVol * mixer::UNITY / 10000;
    if (g_stream >= 0) mixer::setVolume(g_stream, vol);
    for (int v : g_voices) if (v >= 0) mixer::setVolume(v, vol);
}
}

bool streamOpen() {
    if (!mixer::alive(g_stream)) {
        g_stream = mixer::open("плеер", RATE, CHANNELS, mixer::CAT_MUSIC, STREAM_FRAMES);
        if (g_stream < 0) return false;
        applyGains();
    }
    streamFlush();
    mixer::pause(g_stream, false);
    return true;
}

void streamFlush() { if (g_stream >= 0) mixer::flush(g_stream); }
u32 streamQueued() { return g_stream >= 0 ? mixer::queued(g_stream) : 0; }

u32 streamSpace() {
    if (g_stream < 0) return 0;
    if (!ready()) virtualConsume();
    return mixer::space(g_stream);
}

u32 streamWrite(const i16* f, u32 n) {
    if (g_stream < 0) return 0;
    if (!ready()) virtualConsume();
    return mixer::write(g_stream, f, n);
}

bool Voice::open(const char* name) {
    close();
    id_ = mixer::open(name, RATE, CHANNELS, mixer::CAT_VIDEO, STREAM_FRAMES);
    if (id_ < 0) return false;
    for (int& v : g_voices) if (v < 0) { v = id_; break; }
    applyGains();
    return true;
}
void Voice::close() {
    if (id_ < 0) return;
    for (int& v : g_voices) if (v == id_) v = -1;
    mixer::close(id_);
    id_ = -1;
}
u32 Voice::space() const {
    if (id_ < 0) return 0;
    if (!ready()) virtualConsume();
    return mixer::space(id_);
}
u32 Voice::write(const i16* f, u32 n) { return id_ < 0 ? 0 : mixer::write(id_, f, n); }
void Voice::flush() { if (id_ >= 0) mixer::flush(id_); }
void Voice::pause(bool p) { if (id_ >= 0) mixer::pause(id_, p); }

void streamPause(bool p) { if (g_stream >= 0) mixer::pause(g_stream, p); }
bool streamPaused() { return g_stream >= 0 && mixer::paused(g_stream); }
void streamSetVolume(int p) { g_streamVol = p < 0 ? 0 : p > 100 ? 100 : p; applyGains(); }
int  streamVolume() { return g_streamVol; }
void streamScope(i16* out, int n) { mixer::scope(out, n); }

const char* eventFile(Event e) {
    return (e >= 0 && e < SND_COUNT) ? kFiles[e] : "";
}

bool fromFile(Event e) { return (e >= 0 && e < SND_COUNT) && g_snd[e].fromFile; }

u32 lengthMs(Event e) {
    if (e < 0 || e >= SND_COUNT) return 0;
    return (u32)((u64)g_snd[e].frames * 1000 / RATE);
}

void reloadFromFs() {
    if (g_theme == THEME_ZEN || g_theme == THEME_AURORA) return;
    fs::Node* dir = fs::lookup(g_theme == THEME_LEGACY ? LEGACY_DIR : paths::SOUNDS, nullptr);
    if (dir) for (int i = 0; i < SND_COUNT; ++i) loadOne(g_snd[i], dir, kFiles[i]);
    if (g_theme != THEME_FREEDESKTOP) return;
    fs::Node* fd = fs::lookup(FREEDESKTOP_DIR, nullptr);
    if (fd) for (int i = 0; i < SND_COUNT; ++i) if (kFreedesktop[i]) loadOne(g_snd[i], fd, kFreedesktop[i]);
}

void setTheme(int t) {
    if (t == g_theme) return;
    // Голоса держат указатели на старые звуки: сначала тишина, потом подмена.
    stopAll();
    g_theme = t;
    for (Sound& s : g_snd) {
        if (s.owned) heap::kfree(s.owned);
        s = Sound();
    }
    synthesizeDefaults();
    reloadFromFs();
}

int theme() { return g_theme; }
void setEventsOn(bool on) { g_eventsOn = on; }
bool eventsOn() { return g_eventsOn; }

void init() {
    synthesizeDefaults();
    reloadFromFs();
    applyGains();
    g_ready = hda::init();
}

bool ready() { return g_ready || xhci::audioPresent() || bluetoothPresent(); }
const char* deviceName() { const int o = output(); return o == OUT_BT ? "Наушники Bluetooth" : o == OUT_USB ? xhci::audioName() : hda::name(); }

void setVolume(int p) { g_volume = clampMaster(p); applyGains(); }
int  volume() { return g_volume; }
void setMuted(bool m) { g_muted = m; if (m) stopAll(); applyGains(); }
bool muted() { return g_muted; }

void stopAll() { mixer::closeCategory(mixer::CAT_SYSTEM); }

void play(Event e) {
    if (g_muted || !g_eventsOn || e < 0 || e >= SND_COUNT) return;
    const Sound& s = g_snd[e];
    if (!s.data || !s.frames) return;

    if (!ready()) {
        speaker::tone(e == SND_ERROR ? 220 : 880);
        return;
    }

    // Голосов больше не восемь: каждый звук - образец в микшере, лишние просто не звучат.
    if (!ready()) virtualConsume();
    mixer::openSample(kFiles[e], s.data, s.frames, RATE, CHANNELS, mixer::CAT_SYSTEM);
    if (g_ducking && (e == SND_NOTIFY || e == SND_WARN || e == SND_ERROR))
        mixer::duck(mixer::UNITY * DUCK_PERCENT / 100, (u32)((u64)s.frames * 1000 / RATE));
}

void setDucking(bool on) { g_ducking = on; }
bool ducking() { return g_ducking; }
// Громкость категории в той же шкале, что у плеера: квадрат процентов.
void setCategoryVolume(int cat, int pct) {
    pct = clampPct(pct);
    mixer::setCategoryVolume((mixer::Category)cat, pct * pct * mixer::UNITY / 10000);
}
int categoryVolume(int cat) {
    int q = mixer::categoryVolume((mixer::Category)cat);
    int n = 0;
    while (n < 100 && n * n * mixer::UNITY / 10000 < q) ++n;
    return n;
}

void mix(i16* out, u32 frames) { mixer::render(out, frames); }

namespace { volatile int g_output = OUT_HDA; volatile bool g_bt = false, g_btChosen = false; }
void setBluetooth(bool present) { g_bt = g_btChosen = present; }
bool bluetoothPresent() { return g_bt; }
void setOutput(int out) {
    g_btChosen = out == OUT_BT && g_bt;
    if (out != OUT_BT) g_output = out == OUT_USB ? OUT_USB : OUT_HDA;
}
int output() {
    if (g_bt && g_btChosen) return OUT_BT;
    // Гарнитуру выдернули: звук сам возвращается на HDA.
    if (g_output == OUT_USB && !xhci::audioPresent()) return OUT_HDA;
    // HDA нет или не поднялась (панель Мостех: контроллер cAVS, динамики на USB-звуке
    // C-Media), а USB-звук есть: играем туда, иначе звук уходил в никуда.
    if (g_output == OUT_HDA && !g_ready && xhci::audioPresent()) return OUT_USB;
    return g_output;
}
void mixFor(int out, i16* buf, u32 frames) {
    if (output() == out) { mixer::render(buf, frames); return; }
    memset(buf, 0, (u64)frames * CHANNELS * sizeof(i16));
}
bool anyOutput() { return ready(); }
}
