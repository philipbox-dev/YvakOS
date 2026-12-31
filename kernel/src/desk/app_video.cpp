// ЫвакОС - просмотр видео. Форматы: MPEG-1 (pl_mpeg) и MP4 с H.264 (openh264).
#include "applist.hpp"
#include "desk.hpp"
#include "player.hpp"
#include "video_subs.hpp"
#include "../media/player.hpp"
#include "../media/video_marks.hpp"
#include "../ui/locale.hpp"
#include "../audio/audio.hpp"
#include "../drivers/keyboard.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"

namespace yvak::desk {
namespace {
using namespace yvak::ui;
using namespace yvak::keyboard;

constexpr int BAR_H = 64;
constexpr int SPEEDS[] = { 50, 75, 100, 125, 150, 175, 200 };
constexpr const char* SPEED_NAMES[] = { "0,5x", "0,75x", "1x", "1,25x", "1,5x", "1,75x", "2x" };
constexpr int NSPEEDS = 7, NORMAL_SPEED = 2;
constexpr int MAX_SUBS = 8;
constexpr u64 TOAST_MS = 5000;
constexpr u64 SETTLE_MS = 3000;       // столько после открытия место ещё не запоминаем
constexpr u64 SAVE_EVERY_MS = 60000;
constexpr u64 STEP_CHAIN_MS = 600;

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
    char path[1024] = "";
    bool barHot = false;
    u64 lastMove = 0, lastBar = 0;
    int speed = NORMAL_SPEED;
    SubTrack subs;
    char subPath[300] = "";
    char found[MAX_SUBS][300];
    int nfound = 0;
    char toast[96] = "";
    u64 toastUntil = 0, openedAt = 0, savedAt = 0, stepTo = 0, stepAt = 0;

    Video() : Form("Видео", 860, 560) {
        placeKey = "Видео";
        minW = 420; minH = 300;
        setTimer(16);
    }
    ~Video() override { remember(); delete mov; }

    bool sessionItem(int i, char* out, int cap) override { if (i || !(mov && path[0])) return false; scopy(out, path, cap); return true; }
    void sessionSelect(int) override { if (mov) mov->pause(true); }     // само после входа не играет
    // Место, на котором остановились. Досмотренное и едва начатое забываем.
    void remember() {
        u64 now = wm::nowMs();
        if (!mov || !path[0] || now - openedAt < SETTLE_MS) return;
        savedAt = now;
        u64 pos = mov->posMs();
        setVideoMark(path, !mov->ended() && media::marks::worth(pos, mov->durationMs()) ? pos : 0);
    }

    void say(const char* s) {
        scopy(toast, s, sizeof(toast));
        toastUntil = wm::nowMs() + TOAST_MS;
        overlayChanged();
    }
    bool overlay() const { return toast[0] || subs.showing(); }
    void overlayChanged() { wm::dropVideo(this); invalidate(videoRect()); }

    void resume() {
        u64 ms = videoMark(path);
        if (!media::marks::worth(ms, mov->durationMs())) return;
        mov->seekMs(ms);
        char t[16], m[96];
        timeStr(t, ms);
        int k = 0;
        const char* const pieces[] = { locale::part("Продолжаю с "), t, locale::part(". Home - с начала") };
        for (const char* piece : pieces)
            for (const char* c = piece; *c && k < (int)sizeof(m) - 1; ++c) m[k++] = *c;
        m[k] = 0;
        say(m);
    }

    void setSpeed(int i) {
        if (!mov) return;
        speed = iclamp(i, 0, NSPEEDS - 1);
        mov->setSpeed(SPEEDS[speed]);
        say(SPEED_NAMES[speed]);
        invalidate();
    }

    bool loadSubs(const char* p) {
        if (!subs.load(fs::resolve(p, nullptr))) { subPath[0] = 0; say("В этом файле нет субтитров"); return false; }
        scopy(subPath, p, sizeof(subPath));
        overlayChanged();
        return true;
    }
    void noSubs() { subs.clear(); subPath[0] = 0; overlayChanged(); }
    void toggleSubs() {
        if (subs.loaded()) noSubs();
        else if (nfound) loadSubs(found[0]);
        else say("Рядом с фильмом нет субтитров");
    }

    Rect subsBtn() const { return Rect(clientW() - 48, clientH() - BAR_H + 14, 36, 36); }
    Rect speedBtn() const { return Rect(clientW() - 112, clientH() - BAR_H + 14, 60, 36); }

    void speedMenu() {
        MenuItem m[NSPEEDS];
        for (int i = 0; i < NSPEEDS; ++i) m[i] = { SPEED_NAMES[i], nullptr, nullptr, i, false, i == speed };
        Point at = toScreen(speedBtn().x, speedBtn().y);
        Video* self = this;
        showMenu(this, at.x, at.y - NSPEEDS * 36, m, NSPEEDS, [self](int id) { self->setSpeed(id); }, 130);
    }
    void subsMenu() {
        enum { NONE = 100, PICK };
        MenuItem m[MAX_SUBS + 2];
        int n = 0;
        m[n++] = { "Без субтитров", nullptr, nullptr, NONE, false, !subs.loaded() };
        for (int i = 0; i < nfound; ++i) {
            const char* nm = found[i];
            for (const char* c = nm; *c; ++c) if (*c == '/') nm = c + 1;
            m[n++] = { nm, nullptr, nullptr, i, false, subs.loaded() && !strcmp(found[i], subPath) };
        }
        m[n++] = { "Выбрать файл...", "folder-open", nullptr, PICK, false, false };
        Point at = toScreen(subsBtn().x, subsBtn().y);
        Video* self = this;
        showMenu(this, at.x, at.y - n * 36, m, n, [self](int id) {
            if (id == NONE) self->noSubs();
            else if (id == PICK) fileDialog(self, FD_OPEN, "Файл субтитров", nullptr, nullptr, [self](const char* p) { if (p && p[0]) self->loadSubs(p); });
            else if (id >= 0 && id < self->nfound) self->loadSubs(self->found[id]);
        });
    }

    int onDragOver(int, int, const DragData& d) override { return mov && d.count == 1 ? DROP_OPEN : DROP_NONE; }
    void onDrop(int, int, const DragData& d, int) override { loadSubs(d.paths[0]); requestFocus(); }

    bool openFile(fs::Node* f) {
        remember();
        subs.clear();
        subPath[0] = toast[0] = 0;
        nfound = 0;
        speed = NORMAL_SPEED;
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
        fs::pathOf(f, path, sizeof(path));
        setTitle(name);
        openedAt = savedAt = wm::nowMs();
        nfound = findSubs(f, found, MAX_SUBS);
        if (nfound && cfgInt("video.subs", 1)) loadSubs(found[0]);
        if (cfgInt("video.resume", 1)) resume();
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

    Rect seekRect() const { return Rect(90, clientH() - BAR_H + 26, imax(10, clientW() - 310), 12); }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fill(Rect(0, 0, clientW(), clientH()), rgb(0x101014));
        if (!mov) {
            p.textIn(Rect(0, 0, clientW(), clientH() - BAR_H),
                     err[0] ? err : "Откройте файл .mp4 или .mpg", F.body, rgb(0xC8C8D0), AL_CENTER | AL_VCENTER);
        } else {
            Rect r = videoRect();
            const Surface& s = mov->frame();
            if (s.px && r.w > 0) p.blitScaled(s, r, false);
            subs.paint(p, r);
            if (toast[0]) {
                Rect b(r.x + 16, r.y + 16, textWidth(F.body, locale::tr(toast)) + 28, 36);
                p.fillRound(b, 8, rgba(0x000000, 170));
                p.textIn(b, toast, F.body, rgb(0xFFFFFF), AL_CENTER | AL_VCENTER);
            }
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
        p.textIn(speedBtn(), SPEED_NAMES[speed], F.bodySemi, speed == NORMAL_SPEED ? t.text : t.accent, AL_CENTER | AL_VCENTER);
        p.iconCentered("captions", 22, subsBtn(), subs.loaded() ? t.accent : t.textDim);
    }

    void onTimer() override {
        Form::onTimer();
        if (!mov) return;
        bool fresh = mov->pump(wm::nowMs());
        // Полоску времени обновляем раз в полсекунды, кадр - как придёт.
        u64 now = wm::nowMs();
        if (toast[0] && now >= toastUntil) { toast[0] = 0; overlayChanged(); }
        if (subs.at(mov->posMs())) overlayChanged();
        // Плоскость видеокарты закрыла бы субтитры, с ними кадр рисуем в окно.
        if (fresh && (overlay() || !wm::presentVideo(this, mov->frame(), videoRect()))) invalidate(videoRect());
        if (!mov->paused() && now - savedAt > SAVE_EVERY_MS) remember();
        if (now - lastBar > 500) { lastBar = now; invalidate(Rect(0, clientH() - BAR_H, clientW(), BAR_H)); }
    }

    void toggle() {
        if (!mov) return;
        if (mov->ended()) mov->seekMs(0);
        mov->pause(!mov->paused());
        if (mov->paused()) remember();
        invalidate();
    }

    void step(i64 deltaMs) {
        if (!mov) return;
        // Перемотку делает другой поток: при быстрых нажатиях считаем от того места, куда
        // уже попросили, иначе четыре раза по 5 секунд давали одни 5.
        u64 now = wm::nowMs();
        i64 pos = (i64)(now - stepAt < STEP_CHAIN_MS ? stepTo : mov->posMs()) + deltaMs;
        if (pos < 0) pos = 0;
        u64 dur = mov->durationMs();
        if (dur && (u64)pos > dur - 1000) pos = (i64)dur - 1000;
        stepTo = (u64)pos; stepAt = now;
        mov->seekMs(stepTo);
        invalidate();
    }

    void onMouseContent(const MouseEvent& e) override {
        if (e.type != MOUSE_DOWN) return;
        if (e.x < 60 && e.y > clientH() - BAR_H) { toggle(); return; }
        if (mov && speedBtn().contains(e.x, e.y)) { speedMenu(); return; }
        if (mov && subsBtn().contains(e.x, e.y)) { subsMenu(); return; }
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
            case '[': setSpeed(speed - 1); return true;
            case ']': setSpeed(speed + 1); return true;
            case 's': if (mov) toggleSubs(); return true;
            case K_F11: wm::toggleMaximize(this); return true;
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
