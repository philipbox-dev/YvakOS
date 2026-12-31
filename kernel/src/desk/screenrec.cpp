// ЫвакОС - запись экрана в MP4: картинка, звук системы и, если попросили, микрофон.
//
// Кадр снимает поток интерфейса, сразу после вывода: дальше задний буфер уже другой.
// Сжимает и пишет отдельный поток. Не успел сжать - следующий кадр пропускаем, в файле
// у кадров настоящие длительности, поэтому скорость не плывёт. Файл копится в памяти и
// ложится на диск в конце: по кускам на флешку писать долго, и рывки попали бы в запись.
#include "../audio/mic.hpp"
#include "../audio/mixer.hpp"
#include "../cpu/pit.hpp"
#include "../drivers/rtc.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/klog.hpp"
#include "../lib/new.hpp"
#include "../lib/string.h"
#include "../media/mp4enc.hpp"
#include "../media/rec_plan.hpp"
#include "../mem/heap.hpp"
#include "../mem/meminfo.hpp"
#include "../sched/sched.hpp"
#include "../ui/widgets.hpp"
#include "../ui/wm.hpp"
#include "applist.hpp"
#include "fileutil.hpp"

namespace yvak::desk {
using namespace yvak::ui;
namespace mixer = audio::mixer;
namespace rec = media::rec;

namespace {
constexpr u64 STACK = 1024 * 1024;
constexpr u32 RING = 48000;                  // секунда звука
constexpr u32 PART = 4800;
constexpr u64 SEGMENT = 4ull << 20;
constexpr u64 RESERVE = 512ull << 20;        // столько памяти всегда оставляем системе
constexpr u32 START_DELAY_MS = 400;          // меню и рамка выбора успевают исчезнуть
constexpr int NAP_MS = 4;

enum State { R_IDLE, R_SOON, R_ON, R_SAVING, R_DONE };

struct Rec {
    Rect area;
    rec::FrameSize size;
    rec::Pacer pace;
    Surface shot;
    volatile bool full = false;              // в shot лежит кадр, ждёт поток записи
    u64 shotMs = 0;
    volatile bool stop = false;
    u64 startTick = 0, stopMs = 0;
    int micId = -1;
    bool sound = false;
    i16 ring[RING * 2];
    i16 sys[PART * 2], mic[PART];
    u64 audioDone = 0;
    media::Mp4Writer out;
    char dir[256] = {}, name[128] = {};
    const char* error = nullptr;
};

Rec* g_rec = nullptr;
volatile int g_state = R_IDLE;
u64 g_soonTick = 0;
Rect g_soonArea;
int g_shownSec = -1;

u64 msSince(u64 tick) { u32 hz = pit::hz(); return hz ? (pit::ticks() - tick) * 1000 / hz : 0; }

fs::Node* recDir() {
    fs::Node* v = userDir("Видео");
    fs::Node* d = v ? fs::find(v, "Записи экрана") : nullptr;
    return d || !v ? d : fs::mkdir(v, "Записи экрана");
}

void pumpSound(Rec& r, u64 ms, bool last) {
    if (!r.sound) return;
    for (;;) {
        rec::AudioStep s = rec::audioStep(ms, r.audioDone, mixer::tapReady(), last);
        u32 n = s.take ? s.take : s.silence;
        if (!n) return;
        if (n > PART) n = PART;
        if (s.take) n = mixer::tapRead(r.sys, n);
        else memset(r.sys, 0, sizeof(i16) * 2 * n);
        if (!n) return;
        u32 m = r.micId >= 0 ? audio::mic::read(r.micId, r.mic, n) : 0;
        for (u32 i = 0; i < m; ++i) for (int c = 0; c < 2; ++c) {
            int v = r.sys[i * 2 + c] + r.mic[i];
            r.sys[i * 2 + c] = (i16)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
        if (!r.out.audio(r.sys, n)) return;
        r.audioDone += n;
    }
}

bool saveParts(Rec& r, fs::Node* f, u8* buf, u64 size) {
    fs::BigWrite b;
    if (!(f->flags & fs::NF_EXTERNAL) || !fs::bigBegin(f, size, b)) return false;
    for (u64 off = 0; off < size; off += SEGMENT) {
        u64 n = size - off < SEGMENT ? size - off : SEGMENT;
        r.out.read(off, buf, n);
        if (!fs::bigPart(b, off, buf, n)) { fs::bigAbort(b); return false; }
    }
    return fs::bigCommit(f, b);
}

bool save(Rec& r) {
    u64 size = r.out.size();
    MutexGuard g(fs::treeLock());
    fs::Node* d = fs::lookup(r.dir, nullptr);
    if (!d) return false;
    char base[96];
    int k = 0;
    for (; r.name[k] && k < 95; ++k) base[k] = r.name[k];
    base[k] = 0;
    fs::uniqueName(d, base, ".mp4", r.name, sizeof(r.name));
    fs::Node* f = fs::createFile(d, r.name);
    if (!f) return false;
    u8* buf = static_cast<u8*>(heap::kmalloc(SEGMENT));
    bool ok = buf && saveParts(r, f, buf, size);
    if (buf) heap::kfree(buf);
    if (!ok) {
        u8* all = static_cast<u8*>(heap::kmalloc(size));
        if (all) { r.out.read(0, all, size); ok = fs::write(f, (const char*)all, size, false); heap::kfree(all); }
    }
    if (!ok) fs::remove(f);
    return ok;
}

void run(Rec& r) {
    int fps = (int)r.pace.fps;
    if (!r.out.begin(r.size.w, r.size.h, fps, rec::bitrate(r.size.w, r.size.h, fps), r.sound)) {
        r.error = "Кодировщик не запустился.";
        r.stop = true;
    }
    while (!r.stop) {
        bool had = r.full;
        if (had) {
            bool ok = r.out.video(r.shot, r.size.step, r.shotMs);
            r.full = false;
            if (!ok) { r.error = "Не хватило памяти, сохранено до этого места."; r.stop = true; break; }
        }
        pumpSound(r, msSince(r.startTick), false);
        if (meminfo::available() < RESERVE) { r.error = "Память кончается, запись остановлена и сохранена."; r.stop = true; }
        if (!had) sched::nap(NAP_MS);
    }
    if (!r.stopMs) r.stopMs = msSince(r.startTick);
    g_state = R_SAVING;
    pumpSound(r, r.stopMs, true);
    if (!r.out.finish(r.stopMs)) { if (!r.error || r.out.failed()) r.error = "Запись не получилась."; r.name[0] = 0; }
    else if (!save(r)) { r.error = "Запись не поместилась на диск."; r.name[0] = 0; }
    klog::f("запись: %dx%d, %u мс, кадров %u, %u КБ\n", r.size.w, r.size.h, (u32)r.stopMs, r.out.frames(), (u32)(r.out.size() >> 10));
    g_state = R_DONE;
}

[[noreturn]] void worker() {
    for (;;) {
        if (g_state == R_ON && g_rec) run(*g_rec);
        sched::nap(30);
    }
}

bool ensureWorker() {
    static int id = -1;
    if (id >= 0) return true;
    id = sched::create(worker, STACK);
    if (id < 0) return false;
    sched::setName(id, "Запись экрана");
    return true;
}

void drop() {
    if (!g_rec) return;
    mixer::tapClose();
    if (g_rec->micId >= 0) audio::mic::close(g_rec->micId);
    g_rec->shot.release();
    delete g_rec;
    g_rec = nullptr;
}

void fail(const char* why) { g_state = R_IDLE; notifyUrgent("Запись экрана", why, "film", N_WARN); taskbarChanged(); }

void begin(Rect area) {
    if (!ensureWorker()) { fail("Не хватило памяти на запись."); return; }
    Rec* r = new Rec;
    if (!r) { fail("Не хватило памяти на запись."); return; }
    g_rec = r;
    r->area = area;
    r->pace.fps = (u32)iclamp(cfgInt("rec.fps", 30), 10, 60);
    fs::Node* d = recDir();
    if (d) fs::pathOf(d, r->dir, sizeof(r->dir));
    if (!wm::copyRegion(area, r->shot) || !d) { drop(); fail("Не хватило памяти на запись."); return; }
    r->size = rec::frameSize(r->shot.w, r->shot.h);
    if (r->size.w < 16 || r->size.h < 16) { drop(); fail("Слишком маленькая область."); return; }
    stampName("Запись ", r->name, sizeof(r->name));
    r->sound = cfgInt("rec.sound", 1) || cfgInt("rec.mic", 0);
    if (cfgInt("rec.sound", 1)) mixer::tapOpen(r->ring, RING);
    if (cfgInt("rec.mic", 0) && audio::mic::available()) r->micId = audio::mic::open();
    r->startTick = pit::ticks();
    r->pace.due(0);
    r->full = true;
    g_shownSec = -1;
    g_state = R_ON;
    taskbarChanged();
}

void done() {
    Rec* r = g_rec;
    char path[400];
    path[0] = 0;
    if (r->name[0]) {
        int k = 0;
        for (const char* s = r->dir; *s && k < 398; ++s) path[k++] = *s;
        path[k++] = '/';
        for (const char* s = r->name; *s && k < 399; ++s) path[k++] = *s;
        path[k] = 0;
    }
    const char* error = r->error;
    drop();
    g_state = R_IDLE;
    taskbarChanged();
    if (error) notifyUrgent("Запись экрана", error, "film", N_WARN);
    if (!path[0]) return;
    static char last[400];
    memcpy(last, path, sizeof(last));
    notifyAction("Запись экрана", "Сохранено в Видео, Записи экрана.", "film", N_OK, "Смотреть", []() { launch("video", last); });
}
}

bool recActive() { return g_state != R_IDLE; }

int recSeconds() { return g_state == R_ON && g_rec ? (int)(msSince(g_rec->startTick) / 1000) : 0; }

void recStart(Rect area) {
    if (g_state != R_IDLE) return;
    Rect at = wm::pointerArea();
    g_soonArea = area.empty() ? wm::outputArea(at.x + at.w / 2, at.y + at.h / 2) : area;
    g_soonTick = pit::ticks();
    g_state = R_SOON;
    taskbarChanged();
}

void recStop() {
    if (g_state == R_SOON) { g_state = R_IDLE; taskbarChanged(); return; }
    if (g_state != R_ON || !g_rec || g_rec->stop) return;
    g_rec->stopMs = msSince(g_rec->startTick);
    g_rec->stop = true;
}

void recToggle() { if (recActive()) recStop(); else recStart(Rect()); }

void recTick() {
    if (g_state == R_IDLE) return;
    if (g_state == R_SOON) { if (msSince(g_soonTick) >= START_DELAY_MS) begin(g_soonArea); return; }
    if (g_state == R_DONE) { done(); return; }
    if (g_state != R_ON) return;
    Rec& r = *g_rec;
    int sec = recSeconds();
    if (sec != g_shownSec) { g_shownSec = sec; taskbarRepaint(); }
    if (r.stop || r.full) return;
    u64 ms = msSince(r.startTick);
    if (!r.pace.due(ms)) return;
    if (!wm::copyRegion(r.area, r.shot)) { recStop(); return; }
    r.shotMs = ms;
    asm volatile("" ::: "memory");
    r.full = true;
}
}
