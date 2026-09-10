// ЫвакОС - реализация звуковой подсистемы (см. audio.hpp).
#include "audio.hpp"
#include "../drivers/hda.hpp"
#include "../drivers/speaker.hpp"
#include "../mem/heap.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/string.h"

namespace yvak::audio {

using namespace yvak;

namespace {

// ---- Голоса микшера ----
// Восьми хватает с запасом: одновременно звучат от силы два-три системных
// звука, а очередь кликов лучше обрывать, чем копить.
constexpr int VOICES = 8;

struct Voice {
    const i16* data = nullptr;   // переплетённое стерео
    u32 frames = 0;
    u32 pos = 0;
    bool used = false;
};
Voice g_voice[VOICES];

// ---- Банк звуков ----
struct Sound {
    const i16* data = nullptr;   // переплетённое стерео, RATE Гц
    u32 frames = 0;
    void* owned = nullptr;       // не nullptr - буфер наш, из кучи
    bool fromFile = false;       // подменён файлом из папки "Звуки"
};
Sound g_snd[SND_COUNT];

int  g_volume = 70;
bool g_muted = false;
bool g_ready = false;

const char* kFiles[SND_COUNT] = {
    "старт.ykw", "вход.ykw", "клик.ykw", "окно-открыть.ykw", "окно-закрыть.ykw",
    "ошибка.ykw", "готово.ykw", "уведомление.ykw", "выключение.ykw",
};

// ---- Синтез запасных звуков ----
//
// Всё считается целочисленно: в ядре нет FPU (сборка идёт с -mno-sse), так что
// синус берём из маленькой таблицы, а огибающую делаем линейной. Звучит это не
// как студийная библиотека, а как писк из советской "Электроники" - что для
// системы с таким интерфейсом даже к месту.

// Четверть периода синуса, 65 точек, амплитуда 4096. Больше не нужно:
// остальные три четверти получаются отражением.
const i16 kSinQ[65] = {
       0,  100,  201,  301,  401,  501,  601,  700,  799,  897,
     995, 1092, 1189, 1285, 1380, 1474, 1567, 1660, 1751, 1842,
    1931, 2019, 2106, 2191, 2276, 2359, 2440, 2520, 2598, 2675,
    2751, 2824, 2896, 2967, 3035, 3102, 3166, 3229, 3290, 3349,
    3406, 3461, 3513, 3564, 3612, 3659, 3703, 3745, 3784, 3822,
    3857, 3889, 3920, 3948, 3973, 3996, 4017, 4035, 4051, 4064,
    4075, 4084, 4090, 4094, 4096
};

// sin(phase), где phase - 0..65535 на полный оборот. Результат ±4096.
i32 sinFixed(u32 phase) {
    u32 q = (phase >> 14) & 3;              // четверть
    u32 idx = (phase >> 8) & 0x3F;          // 0..63 внутри четверти
    i32 v;
    switch (q) {
        case 0: v =  kSinQ[idx];      break;
        case 1: v =  kSinQ[64 - idx]; break;
        case 2: v = -kSinQ[idx];      break;
        default: v = -kSinQ[64 - idx]; break;
    }
    return v;
}

// Один "слой" синтеза: тон с линейным скольжением частоты и своей огибающей.
struct Partial {
    u32 fromHz, toHz;      // частота в начале и в конце слоя
    u32 startMs, lenMs;    // когда начинается и сколько длится
    u16 amp;               // амплитуда 0..1000
};

// Отрендерить набор слоёв в свежий буфер кучи. Возвращает false, если памяти нет.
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
            // Частота линейно едет от fromHz к toHz.
            u32 hz = pt.fromHz + (u32)(((i64)pt.toHz - (i64)pt.fromHz) * (i64)i / (i64)fl);
            phase += (u32)(((u64)hz << 16) / RATE);

            // Огибающая: короткая атака (не щёлкает) + линейное затухание.
            u32 att = fl / 16; if (!att) att = 1;
            i32 env = (i < att) ? (i32)(1000 * i / att)
                                : (i32)(1000 - (i32)(1000 * (i - att) / (fl - att + 1)));
            if (env < 0) env = 0;

            i32 v = sinFixed(phase) * (i32)pt.amp / 1000 * env / 1000;   // ±4096
            v = v * 7;                                                   // до ±~28000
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

void synthesizeDefaults() {
    // Старт: восходящее трезвучие - "система поднялась".
    { const Partial p[] = { {392,392,0,220,900}, {523,523,150,260,900}, {659,659,300,420,900} };
      render(g_snd[SND_START], p, 3, 760); }
    // Вход: та же мысль, но короче и выше - "тебя узнали".
    { const Partial p[] = { {523,523,0,140,900}, {784,784,110,300,850} };
      render(g_snd[SND_LOGIN], p, 2, 440); }
    // Клик: очень короткий высокий щелчок. Длиннее делать нельзя - задолбает.
    { const Partial p[] = { {1800,1200,0,35,600} };
      render(g_snd[SND_CLICK], p, 1, 40); }
    // Окно открылось / закрылось: короткий свип вверх и вниз.
    { const Partial p[] = { {500,900,0,90,700} };
      render(g_snd[SND_WIN_OPEN], p, 1, 100); }
    { const Partial p[] = { {900,500,0,90,700} };
      render(g_snd[SND_WIN_CLOSE], p, 1, 100); }
    // Ошибка: низкая нисходящая пара - ни с чем не спутаешь.
    { const Partial p[] = { {330,330,0,140,1000}, {247,247,120,300,1000} };
      render(g_snd[SND_ERROR], p, 2, 430); }
    // Готово: короткая восходящая терция.
    { const Partial p[] = { {587,587,0,110,850}, {880,880,90,220,850} };
      render(g_snd[SND_DONE], p, 2, 320); }
    // Уведомление: две одинаковые ноты.
    { const Partial p[] = { {880,880,0,90,800}, {880,880,140,140,800} };
      render(g_snd[SND_NOTIFY], p, 2, 300); }
    // Выключение: длинный уход вниз.
    { const Partial p[] = { {659,392,0,420,900}, {330,196,300,500,700} };
      render(g_snd[SND_SHUTDOWN], p, 2, 820); }
}

// ---- Загрузка звуков из ФС ----
struct __attribute__((packed)) YkwHeader {
    u8  magic[4];      // 'Y' 'K' 'W' '1'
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
    if (h->rate != RATE || h->channels != CHANNELS) return;   // конвертер обязан был привести
    u64 need = sizeof(YkwHeader) + (u64)h->frames * CHANNELS * sizeof(i16);
    if (need > f->size || h->frames == 0) return;

    // Данные лежат прямо в ФС и никуда не денутся - играем по месту, без копии.
    if (s.owned) { heap::kfree(s.owned); s.owned = nullptr; }
    s.data = reinterpret_cast<const i16*>(f->data + sizeof(YkwHeader));
    s.frames = h->frames;
    s.fromFile = true;
}

} // namespace

const char* eventFile(Event e) {
    return (e >= 0 && e < SND_COUNT) ? kFiles[e] : "";
}

bool fromFile(Event e) { return (e >= 0 && e < SND_COUNT) && g_snd[e].fromFile; }

u32 lengthMs(Event e) {
    if (e < 0 || e >= SND_COUNT) return 0;
    return (u32)((u64)g_snd[e].frames * 1000 / RATE);
}

void reloadFromFs() {
    fs::Node* dir = fs::find(fs::root(), "Звуки");
    if (!dir) return;
    for (int i = 0; i < SND_COUNT; ++i) loadOne(g_snd[i], dir, kFiles[i]);
}

void init() {
    synthesizeDefaults();
    reloadFromFs();
    g_ready = hda::init();
}

bool ready() { return g_ready; }
const char* deviceName() { return hda::name(); }

void setVolume(int p) { if (p < 0) p = 0; if (p > 100) p = 100; g_volume = p; }
int  volume() { return g_volume; }
void setMuted(bool m) { g_muted = m; if (m) stopAll(); }
bool muted() { return g_muted; }

void stopAll() {
    for (auto& v : g_voice) { v.used = false; v.data = nullptr; }
}

void play(Event e) {
    if (g_muted || e < 0 || e >= SND_COUNT) return;
    const Sound& s = g_snd[e];
    if (!s.data || !s.frames) return;

    if (!g_ready) {
        // Звуковой карты нет - не молчим совсем: пищалка хотя бы обозначит
        // событие. На старом железе это единственный доступный звук.
        speaker::tone(e == SND_ERROR ? 220 : 880);
        return;
    }

    // Свободный голос, а если все заняты - самый "старый" (дальше всех проигранный).
    int slot = -1;
    for (int i = 0; i < VOICES; ++i) if (!g_voice[i].used) { slot = i; break; }
    if (slot < 0) {
        u32 best = 0;
        for (int i = 0; i < VOICES; ++i) {
            u32 left = g_voice[i].frames - g_voice[i].pos;
            if (slot < 0 || left < best) { best = left; slot = i; }
        }
    }
    g_voice[slot].data = s.data;
    g_voice[slot].frames = s.frames;
    g_voice[slot].pos = 0;
    g_voice[slot].used = true;
}

void mix(i16* out, u32 frames) {
    memset(out, 0, (u64)frames * CHANNELS * sizeof(i16));
    if (g_muted) return;
    const i32 vol = g_volume;
    for (auto& v : g_voice) {
        if (!v.used || !v.data) continue;
        u32 n = v.frames - v.pos;
        if (n > frames) n = frames;
        const i16* src = v.data + (u64)v.pos * CHANNELS;
        for (u32 i = 0; i < n * CHANNELS; ++i) {
            i32 acc = out[i] + (i32)src[i] * vol / 100;
            if (acc > 32767) acc = 32767; else if (acc < -32768) acc = -32768;
            out[i] = (i16)acc;
        }
        v.pos += n;
        if (v.pos >= v.frames) { v.used = false; v.data = nullptr; }
    }
}

} // namespace yvak::audio
