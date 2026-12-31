// ЫвакОС - кадры видео считаются отдельным потоком. Раньше openh264 крутился прямо в
// таймере окна: кадр 1080p занимает десятки миллисекунд, и на это время вставало всё,
// от курсора до перерисовки, отсюда и микрофризы. Теперь окно только показывает готовое.
// Поток живёт на любом ядре, кроме нулевого: там интерфейс, и перемотка (досчитать кадры от
// опорного) отнимала у него сотни миллисекунд.
#include "player.hpp"
#include "../cpu/pit.hpp"
#include "../cpu/smp.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"
#include "../sched/sched.hpp"

namespace yvak::media {
namespace {
constexpr int MAX_VIDEOS = 4;
constexpr u32 IDLE_NAP_MS = 2;
constexpr u64 THREAD_STACK = 1024 * 1024;

class Threaded;
Threaded* volatile g_slots[MAX_VIDEOS] = {};
bool g_threadUp = false;
bool startThread();

class Threaded : public Player {
public:
    explicit Threaded(Player* inner)
        : in_(inner), w_(inner->width()), h_(inner->height()), dur_(inner->durationMs()) {}
    ~Threaded() override {
        for (int i = 0; i < MAX_VIDEOS; ++i) if (g_slots[i] == this) leaving_ = true;
        while (leaving_) sched::nap(IDLE_NAP_MS);
        delete in_;  // после release() тут nullptr
        buf_[0].release();
        buf_[1].release();
    }
    void release() { in_ = nullptr; }
    bool attach() {
        if (!startThread()) return false;
        for (int i = 0; i < MAX_VIDEOS; ++i) if (!g_slots[i]) { g_slots[i] = this; return true; }
        return false;
    }

    int width() const override { return w_; }
    int height() const override { return h_; }
    u64 durationMs() const override { return dur_; }
    u64 posMs() const override { return pos_; }
    bool ended() const override { return ended_; }
    bool paused() const override { return paused_; }
    void pause(bool p) override { paused_ = p; pauseWanted_ = true; }
    bool seekMs(u64 ms) override { seekTo_ = ms; seekWanted_ = true; ended_ = false; return true; }
    void setSpeed(int pct) override { speed_ = pct; speedWanted_ = true; }
    bool pump(u64) override {
        u64 made = made_;
        bool fresh = made != shown_;
        shown_ = made;
        return fresh;
    }
    const ui::Surface& frame() const override { return buf_[front_]; }

    // Дальше всё только из потока видео.
    bool leaving() const { return leaving_; }
    void left() { leaving_ = false; }
    void step(u64 now) {
        if (pauseWanted_) { pauseWanted_ = false; in_->pause(paused_); }
        if (speedWanted_) { speedWanted_ = false; in_->setSpeed(speed_); }
        if (seekWanted_) { seekWanted_ = false; in_->seekMs(seekTo_); }
        if (in_->pump(now)) copyFrame();
        pos_ = in_->posMs();
        ended_ = in_->ended();
    }

private:
    void copyFrame() {
        const ui::Surface& s = in_->frame();
        int back = 1 - front_;
        ui::Surface& d = buf_[back];
        if (d.w != s.w || d.h != s.h) { d.release(); if (!d.alloc(s.w, s.h)) return; }
        for (int y = 0; y < s.h; ++y) memcpy(d.row(y), s.row(y), (u64)s.w * 4);
        front_ = back;
        made_ = made_ + 1;
    }

    Player* in_;
    int w_, h_;
    u64 dur_;
    ui::Surface buf_[2];
    volatile int front_ = 0, speed_ = 100;
    volatile u64 made_ = 0, pos_ = 0, seekTo_ = 0;
    u64 shown_ = 0;
    volatile bool ended_ = false, paused_ = false, pauseWanted_ = false, seekWanted_ = false, speedWanted_ = false, leaving_ = false;
};

[[noreturn]] void thread() {
    for (;;) {
        u64 hz = pit::hz() ? pit::hz() : 1000;
        for (int i = 0; i < MAX_VIDEOS; ++i) {
            Threaded* v = g_slots[i];
            if (!v) continue;
            if (v->leaving()) { g_slots[i] = nullptr; v->left(); continue; }
            v->step(pit::ticks() * 1000 / hz);
        }
        sched::nap(IDLE_NAP_MS);
    }
}

bool startThread() {
    if (g_threadUp) return true;
    int id = sched::create(thread, THREAD_STACK);
    if (id < 0) return false;
    sched::setName(id, "Видео");
    int cpus = smp::count();
    if (cpus > 1) sched::setCpuMask(id, (cpus >= 32 ? ~0u : (1u << cpus) - 1) & ~1u);
    g_threadUp = true;
    return true;
}
}

Player* threaded(Player* inner) {
    if (!inner) return nullptr;
    Threaded* t = new Threaded(inner);
    if (t->attach()) return t;
    // Поток не поднялся или все места заняты: играем как раньше, из окна.
    t->release();
    delete t;
    return inner;
}
}
