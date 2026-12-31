// ЫвакОС - микрофон (см. mic.hpp).
#include "mic.hpp"
#include "micring.hpp"
#include "../drivers/hda.hpp"
#include "../drivers/hdainput.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../lib/lock.hpp"

namespace yvak::audio::mic {
namespace {
constexpr u32 RING = 96000;        // 2 с при 48 кГц
constexpr int MAX_READERS = 8;
constexpr u32 CONVERT_CAP = 4096;  // отсчётов за один пакет USB с запасом

MicRing<RING> g_ring;
MicConvert g_conv;
hda::input::Mono g_mono;
Lock g_lk;
struct Reader { bool used; u64 pos; };
Reader g_readers[MAX_READERS] = {};
int g_open = 0;

bool g_usb = false;
u32 g_usbRate = 0;
int g_usbCh = 0, g_usbBytes = 0;
char g_usbName[64] = "USB-микрофон";
bool g_hdaOn = false;
volatile u32 g_peak = 0;
u32 g_loudest = 0;                 // за всё время, пока слушают: для журнала

void notePeak(const i16* s, u32 n) {
    u32 p = g_peak;
    for (u32 i = 0; i < n; ++i) { i32 v = s[i] < 0 ? -s[i] : s[i]; if ((u32)v > p) p = (u32)v; }
    g_peak = p;
    if (p > g_loudest) g_loudest = p;
}

// Вход HDA тянем сами, когда кто-то слушает, а USB-микрофона нет.
void pullHda() {
    if (g_usb || !g_hdaOn) return;
    i16 st[2048];
    for (int guard = 0; guard < 8; ++guard) {
        u32 n = hda::captureRead(st, 1024);          // стерео кадры 48 кГц
        if (!n) break;
        i16 mono[1024];
        g_mono.run(st, n, mono);
        notePeak(mono, n);
        g_ring.push(mono, n);
    }
}

void startHda() {
    if (g_usb || g_hdaOn || !hda::captureAvailable()) return;
    g_hdaOn = hda::captureStart();
}
void stopHda() { if (g_hdaOn) { hda::captureStop(); g_hdaOn = false; } }
}

bool available() { return g_usb || hda::captureAvailable(); }
const char* name() { return g_usb ? g_usbName : hda::captureAvailable() ? hda::captureInputName() : "нет микрофона"; }

int open() {
    Guard g(g_lk);
    if (!available()) return -1;
    for (int i = 0; i < MAX_READERS; ++i) {
        if (g_readers[i].used) continue;
        g_readers[i] = Reader{ true, g_ring.written };
        if (g_open++ == 0) { g_loudest = 0; startHda(); }
        return i;
    }
    return -1;
}

void close(int id) {
    Guard g(g_lk);
    if (id < 0 || id >= MAX_READERS || !g_readers[id].used) return;
    g_readers[id].used = false;
    if (--g_open) return;
    stopHda();
    klog::f("микрофон: %s, самое громкое %u из 32767\n", name(), g_loudest);
}

u32 read(int id, i16* out, u32 max) {
    Guard g(g_lk);
    if (id < 0 || id >= MAX_READERS || !g_readers[id].used) return 0;
    pullHda();
    return g_ring.read(g_readers[id].pos, out, max);
}

u32 pending(int id) {
    Guard g(g_lk);
    if (id < 0 || id >= MAX_READERS || !g_readers[id].used) return 0;
    pullHda();
    return g_ring.available(g_readers[id].pos);
}

u32 peak() { u32 p = g_peak; g_peak = 0; return p; }

void usbAttach(const char* devName, u32 rate, int channels, int bytes) {
    Guard g(g_lk);
    stopHda();
    g_usb = true; g_usbRate = rate; g_usbCh = channels; g_usbBytes = bytes;
    g_conv = MicConvert{};
    if (devName && devName[0]) { int n = 0; while (devName[n] && n < 63) { g_usbName[n] = devName[n]; ++n; } g_usbName[n] = 0; }
    klog::f("микрофон: %s, %u Гц, каналов %d, %d бит\n", g_usbName, rate, channels, bytes * 8);
}

void usbDetach() {
    Guard g(g_lk);
    g_usb = false;
    if (g_open) startHda();
    klog::f("микрофон: USB отключён\n");
}

void usbPush(const u8* data, u32 bytes) {
    if (!g_usb || !g_usbCh || !g_usbBytes) return;
    u32 frames = bytes / (u32)(g_usbCh * g_usbBytes);
    if (!frames) return;
    i16 out[CONVERT_CAP];
    u32 n = g_conv.run(data, frames, g_usbCh, g_usbBytes, g_usbRate, out, CONVERT_CAP);
    notePeak(out, n);
    // Пишет поток USB, читают другие: запись отсчётов до счётчика, счётчик последним.
    g_ring.push(out, n);
}
}
