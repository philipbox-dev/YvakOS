// ЫвакОС - просмотр видео. Форматы: MPEG-1 (pl_mpeg) и MP4 с H.264 (openh264).
#include "applist.hpp"
#include "desk.hpp"
#include "player.hpp"
#include "../media/player.hpp"
#include "../audio/audio.hpp"
#include "../drivers/keyboard.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"

namespace yvak::desk {
namespace {
using namespace yvak::ui;
using namespace yvak::keyboard;

constexpr int BAR_H = 64;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

void timeStr(char* out, u64 ms) {
    u32 s = (u32)(ms / 1000), m = s / 60;
    s %= 60;
    int k = 0;
    if (m >= 10) out[k++] = (char)('0' + m / 10 % 10);
    out[k++] = (char)('0' + m % 10);
    out[k++] = ':';
    out[k++] = (char)('0' + s / 10);
    out[k++] = (char)('0' + s % 10);
    out[k] = 0;
}

class Video : public Form {
public:
    media::Player* mov = nullptr;
    char name[128] = "";
    char err[96] = "";
    bool barHot = false;
    u64 lastMove = 0, lastBar = 0;

    Video() : Form("Видео", 860, 560) {
        placeKey = "Видео";
        minW = 420; minH = 300;
        setTimer(16);
    }
    ~Video() override { delete mov; }

    bool openFile(fs::Node* f) {
        delete mov;
        mov = nullptr;
        err[0] = 0;
        if (!f || f->isDir) { scopy(err, "Файл недоступен", sizeof(err)); return false; }
        // Звуковой поток один на всех: без этого видео шло поверх открытого трека.
        player::stop();
        media::Source* s = media::fsrc::openNode(f);
        mov = s ? media::openVideo(s, f->name) : nullptr;
        if (!mov) {
            scopy(err, "Не получилось открыть это видео", sizeof(err));
            invalidate();
            return false;
        }
        scopy(name, f->name, sizeof(name));
        setTitle(name);
        invalidate();
        return true;
    }

    // Больше Full HD свой декодер не тянет: H.264 у нас в один поток, 4K шёл 18 кадров
    // из 30 с растущим отставанием. FFmpeg в yplay декодирует на всех ядрах.
    bool tooBig() const { return mov && (i64)mov->width() * mov->height() > 1920 * 1088; }

    Rect videoRect() const {
        int w = clientW(), h = clientH() - BAR_H;
        if (!mov || h <= 0) return Rect(0, 0, w, imax(0, h));
        int vw = mov->width(), vh = mov->height();
        int sw = w, sh = (int)((i64)vh * w / vw);
        if (sh > h) { sh = h; sw = (int)((i64)vw * h / vh); }
        return Rect((w - sw) / 2, (h - sh) / 2, sw, sh);
    }

    Rect seekRect() const { return Rect(90, clientH() - BAR_H + 26, imax(10, clientW() - 190), 12); }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fill(Rect(0, 0, clientW(), clientH()), rgb(0x101014));
        if (!mov) {
            p.textIn(Rect(0, 0, clientW(), clientH() - BAR_H),
                     err[0] ? err : "Откройте файл .mpg", F.body, rgb(0xC8C8D0), AL_CENTER | AL_VCENTER);
        } else {
            Rect r = videoRect();
            const Surface& s = mov->frame();
            if (s.px && r.w > 0) p.blitScaled(s, r, false);
        }

        Rect bar(0, clientH() - BAR_H, clientW(), BAR_H);
        if (!p.visible(bar)) return;
        p.fill(bar, t.card);
        p.fill(Rect(bar.x, bar.y, bar.w, 2), t.ink);

        bool play = mov && !mov->paused() && !mov->ended();
        p.icon(play ? "pause" : "play", 24, 28, bar.y + 20, t.text);

        u64 pos = mov ? mov->posMs() : 0, dur = mov ? mov->durationMs() : 0;
        Rect sr = seekRect();
        p.fillRound(sr, 6, t.window);
        p.strokeRound(sr, 6, 2, t.ink);
        if (dur) {
            int w = (int)((i64)(sr.w - 6) * (i64)pos / (i64)dur);
            if (w > 0) p.fillRound(Rect(sr.x + 3, sr.y + 3, w, sr.h - 6), 3, t.accent);
        }
        char a[12], b[12];
        timeStr(a, pos); timeStr(b, dur);
        char l[32]; int k = 0;
        for (const char* c = a; *c; ++c) l[k++] = *c;
        l[k++] = ' '; l[k++] = '/'; l[k++] = ' ';
        for (const char* c = b; *c; ++c) l[k++] = *c;
        l[k] = 0;
        p.text(sr.right() + 14, bar.y + 22, l, F.small, t.textDim);
    }

    void onTimer() override {
        Form::onTimer();
        if (!mov) return;
        bool fresh = mov->pump(wm::nowMs());
        // Полоску времени обновляем раз в полсекунды, кадр - как придёт.
        u64 now = wm::nowMs();
        if (fresh && !wm::presentVideo(this, mov->frame(), videoRect())) invalidate(videoRect());
        if (now - lastBar > 500) { lastBar = now; invalidate(Rect(0, clientH() - BAR_H, clientW(), BAR_H)); }
    }

    void toggle() {
        if (!mov) return;
        if (mov->ended()) mov->seekMs(0);
        mov->pause(!mov->paused());
        invalidate();
    }

    void step(i64 deltaMs) {
        if (!mov) return;
        i64 pos = (i64)mov->posMs() + deltaMs;
        if (pos < 0) pos = 0;
        u64 dur = mov->durationMs();
        if (dur && (u64)pos > dur - 1000) pos = (i64)dur - 1000;
        mov->seekMs((u64)pos);
        invalidate();
    }

    void onMouseContent(const MouseEvent& e) override {
        if (e.type != MOUSE_DOWN) return;
        if (e.x < 60 && e.y > clientH() - BAR_H) { toggle(); return; }
        Rect sr = seekRect();
        if (mov && sr.inset(-6, -10).contains(e.x, e.y) && mov->durationMs()) {
            i64 ms = (i64)mov->durationMs() * (e.x - sr.x) / imax(1, sr.w);
            mov->seekMs((u64)imax(0, (int)ms));
            invalidate();
            return;
        }
        if (e.y < clientH() - BAR_H) toggle();
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (!e.down) return false;
        switch (e.key) {
            case ' ': case K_ENTER: toggle(); return true;
            case K_LEFT: step(-5000); return true;
            case K_RIGHT: step(5000); return true;
            case K_HOME: if (mov) { mov->seekMs(0); invalidate(); } return true;
            default: return false;
        }
    }
};
}

Window* launchVideo(const char* arg) {
    Video* v = new Video();
    if (arg && arg[0]) {
        fs::Node* f = fs::resolve(arg, nullptr);
        // Сами умеем H.264 и MPEG-1. HEVC в .mp4, VP9, AV1 и прочее отдаём FFmpeg из корня
        // Linux (yplay), если он есть, иначе остаётся окно с объяснением.
        if (!v->openFile(f) && f && !f->isDir && launchLinuxPlayer(arg)) { delete v; return nullptr; }
        if (v->tooBig() && cfgInt("video.bigToLinux", 1) && launchLinuxPlayer(arg)) { delete v; return nullptr; }
    }
    v->centerOn(nullptr);
    wm::add(v, true);
    return v;
}
}
