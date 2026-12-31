// ЫвакОС - голосовые сообщения Телеграма: запись с входа карты, сжатие в Opus на лету,
// волна для пузыря (100 уровней по 5 бит) и отправка как voice.ogg.
#include "tg_app.hpp"
#include "../audio/mic.hpp"
#include "../media/opusenc.hpp"
#include "../lib/new.hpp"
#include "../ui/wm.hpp"

namespace yvak::desk {
using namespace tg;
namespace {
constexpr int BITRATE = 32000;          // как у голосовых в официальных клиентах
constexpr u32 MAX_MS = 15 * 60 * 1000;  // дальше обрезаем, чтобы не съесть память
constexpr int MAX_PEAKS = 9000;         // пик на каждые 100 мс, 15 минут

media::OpusWriter* g_w = nullptr;
PeerKey g_to{};
u64 g_startMs = 0;
u8 g_peaks[MAX_PEAKS];
int g_npeaks = 0;
u32 g_blockPeak = 0, g_blockN = 0;
int g_level = 0;
char g_err[96] = "";
i16 g_mono[2048];
int g_mic = -1;

void stopMic() { if (g_mic >= 0) audio::mic::close(g_mic); g_mic = -1; }

void stopAll() {
    stopMic();
    delete g_w;
    g_w = nullptr;
}

void copy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
}

bool tgVoiceActive() { return g_w != nullptr; }
const char* tgVoiceError() { return g_err; }
int tgVoiceLevel() { return g_level; }
u32 tgVoiceMs() { return g_w ? g_w->durationMs() : 0; }

bool tgVoiceStart(PeerKey to) {
    g_err[0] = 0;
    if (g_w) return true;
    if (!audio::mic::available()) { copy(g_err, "Нет входа для записи: микрофон не найден.", sizeof(g_err)); return false; }
    g_w = new media::OpusWriter();
    if (!g_w || !g_w->begin(1, BITRATE, true)) { stopAll(); copy(g_err, "Кодировщик Opus не запустился.", sizeof(g_err)); return false; }
    if ((g_mic = audio::mic::open()) < 0) { stopAll(); copy(g_err, "Запись не запустилась.", sizeof(g_err)); return false; }
    g_to = to;
    g_startMs = wm::nowMs();
    g_npeaks = 0; g_blockPeak = 0; g_blockN = 0; g_level = 0;
    return true;
}

// Забрать записанное из карты и сжать. Зовётся из таймера окна.
void tgVoicePump() {
    if (!g_w) return;
    for (;;) {
        u32 n = audio::mic::read(g_mic, g_mono, 2048);
        if (!n) break;
        for (u32 i = 0; i < n; ++i) {
            const i32 m = g_mono[i];
            u32 a = (u32)(m < 0 ? -m : m);
            if (a > g_blockPeak) g_blockPeak = a;
            if (++g_blockN == 4800) {           // 100 мс
                if (g_npeaks < MAX_PEAKS) g_peaks[g_npeaks++] = (u8)(g_blockPeak >> 7);
                g_level = (int)(g_blockPeak * 100 / 32768);
                g_blockPeak = 0; g_blockN = 0;
            }
        }
        if (!g_w->push(g_mono, n)) { copy(g_err, "Не хватило памяти на запись.", sizeof(g_err)); tgVoiceCancel(); return; }
    }
    if (g_w->durationMs() >= MAX_MS) tgVoiceSend();
}

void tgVoiceCancel() { stopAll(); }

void tgVoiceSend() {
    if (!g_w) return;
    tgVoicePump();
    if (!g_w) return;
    stopMic();
    u32 ms = g_w->durationMs();
    if (ms < 500) { stopAll(); copy(g_err, "Слишком короткое голосовое.", sizeof(g_err)); return; }
    if (!g_w->finish()) { stopAll(); copy(g_err, "Кодировщик Opus не дописал файл.", sizeof(g_err)); return; }
    u32 size = 0;
    u8* data = g_w->take(size);
    stopAll();
    if (!data) { copy(g_err, "Нет данных.", sizeof(g_err)); return; }
    // Волна: 100 столбиков, каждый - наибольший пик своего отрезка, по шкале 0..31
    // относительно самого громкого места.
    u8 wave[100];
    int top = 1;
    for (int i = 0; i < g_npeaks; ++i) if (g_peaks[i] > top) top = g_peaks[i];
    for (int k = 0; k < 100; ++k) {
        int a = g_npeaks * k / 100, b = g_npeaks * (k + 1) / 100;
        if (b <= a) b = a + 1;
        int m = 0;
        for (int i = a; i < b && i < g_npeaks; ++i) if (g_peaks[i] > m) m = g_peaks[i];
        wave[k] = (u8)(m * 31 / top);
    }
    u64 token = tgUploadBegin(g_to, "Голосовое", (int)(size >> 10));
    uploadVoice(g_to, data, size, (int)((ms + 500) / 1000), wave, token);
}
}
