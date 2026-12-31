// ЫвакОС - верхняя полоса проигрывателя Телеграма. Висит над любым чатом: список треков
// снимается при запуске из того чата, где нажали, и дальше живёт сам по себе.
#include "applist.hpp"
#include "fileutil.hpp"
#include "player.hpp"
#include "tg_app.hpp"
#include "tg_view_util.hpp"
#include "../audio/audio.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/string.h"
#include "../ui/wm.hpp"

namespace yvak::desk {
using namespace tg;
namespace {
constexpr int MAX_TRACKS = 100, BTN = 36, SEEK_HIT = 8, VOL_STEP = 5, RESTART_MS = 3000;
constexpr int LIST_W = 420, LIST_ROW = 40, LIST_ROWS = 10, TITLE_LEFT = BTN * 3 + 8;
constexpr int SPEEDS[] = { 100, 125, 150, 200 };
constexpr u32 LIST_FLAGS = WF_POPUP | WF_TOPMOST | WF_TRANSIENT | WF_NOTASKBAR | WF_MENU;

enum Zone { Z_NONE, Z_PREV, Z_PLAY, Z_NEXT, Z_TITLE, Z_VOLUME, Z_SHUFFLE, Z_REPEAT, Z_SPEED, Z_CLOSE, Z_SEEK };
enum Repeat { R_OFF, R_ALL, R_ONE };

TgTrack* g_tracks = nullptr;
int g_wanted = 0;
int g_n = 0, g_cur = -1, g_repeat = R_OFF, g_speedIdx = 0;
bool g_shuffle = false;
u64 g_token = 0;

int zoneAt(Rect r, int x, int y) {
    if (y >= r.bottom() - SEEK_HIT) return Z_SEEK;
    int rel = x - r.x;
    if (rel < BTN * 3 + 4) return rel < BTN + 4 ? Z_PREV : rel < BTN * 2 + 4 ? Z_PLAY : Z_NEXT;
    int fromRight = r.right() - x;
    if (fromRight < BTN) return Z_CLOSE;
    if (fromRight < BTN * 2 + 8) return Z_SPEED;
    if (fromRight < BTN * 3 + 8) return Z_REPEAT;
    if (fromRight < BTN * 4 + 8) return Z_SHUFFLE;
    if (fromRight < BTN * 5 + 8) return Z_VOLUME;
    return Z_TITLE;
}

void step(int dir);
bool ours() { return player::stepper() == step; }

void playFile(fs::Node* f) {
    if (f && fs::load(f)) {
        if (!ours()) player::hold();
        if (player::play(f)) { player::setStep(step); player::setSpeed(SPEEDS[g_speedIdx]); repaintTelegram(); return; }
    }
    notify("Ывакграм", "Этот звук не получается проиграть.", "app-telegram", N_WARN);
}

void go(int i) {
    if (i < 0 || i >= g_n) return;
    g_cur = i;
    g_wanted = g_tracks[i].id;
    const TgTrack& t = g_tracks[i];
    fs::Node* dir = tgDownloads();
    fs::Node* f = dir ? fs::find(dir, t.name) : nullptr;
    if (f && fs::sizeOf(f) == t.file.size) { g_token = 0; playFile(f); return; }
    g_token = tgvNextToken();
    download(g_token, t.file);
    repaintTelegram();
}

int nextIndex(int dir) {
    if (g_n < 2) return g_repeat == R_ALL ? g_cur : -1;
    if (g_shuffle) {
        int r = (int)((wm::nowMs() * 2654435761ull) >> 8) % (g_n - 1);
        return r >= g_cur ? r + 1 : r;
    }
    int i = g_cur + dir;
    if (i >= 0 && i < g_n) return i;
    return g_repeat == R_ALL ? (i + g_n) % g_n : -1;
}

void finishBar() {
    g_cur = -1;
    g_token = 0;
    if (ours() && !player::resume()) player::stop();
    repaintTelegram();
}

void step(int dir) {
    if (dir < 0 && player::posMs() > RESTART_MS) { player::seekMs(0); return; }
    int i = nextIndex(dir);
    if (i >= 0) go(i);
}

class TrackList : public Window {
public:
    TrackList() : Window("", LIST_W, imin(g_n, LIST_ROWS) * LIST_ROW, LIST_FLAGS) {
        scroll_ = imax(0, g_cur - LIST_ROWS / 2) * LIST_ROW;
        clampScroll();
    }
    void paint(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fill(Rect(0, 0, clientW(), clientH()), t.card);
        for (int i = 0; i < g_n; ++i) {
            Rect r(0, i * LIST_ROW - scroll_, clientW(), LIST_ROW);
            if (r.bottom() < 0 || r.y >= clientH()) continue;
            if (i == hover_) p.fill(r, t.hover);
            p.iconCentered(i == g_cur ? (player::paused() ? "pause" : "audio-lines") : "file-audio", 18, Rect(r.x + 8, r.y, 28, r.h),
                           i == g_cur ? t.accent : t.textDim);
            p.textIn(Rect(r.x + 44, r.y, r.w - 56, r.h), g_tracks[i].title, i == g_cur ? F.bodySemi : F.body, t.text,
                     AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }
        p.strokeRound(Rect(0, 0, clientW(), clientH()), 0, 1, t.divider);
    }
    void onMouse(const MouseEvent& e) override {
        int h = e.type == MOUSE_LEAVE ? -1 : (e.y + scroll_) / LIST_ROW;
        if (h >= g_n) h = -1;
        if (h != hover_) { hover_ = h; invalidate(); }
        if (e.type == MOUSE_WHEEL) { scroll_ -= e.wheel * LIST_ROW; clampScroll(); invalidate(); }
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT && h >= 0) { go(h); close(); }
    }
private:
    void clampScroll() { scroll_ = iclamp(scroll_, 0, imax(0, g_n * LIST_ROW - clientH())); }
    int scroll_ = 0, hover_ = -1;
};

void paintVolume(Painter& p, Rect r, Color c) {
    int v = audio::volume();
    const char* ic = audio::muted() || v == 0 ? "volume-x" : v < 50 ? "volume-1" : "volume-2";
    p.iconCentered(ic, 18, r, c);
}
}

void tgPlayerHold() { if (!ours()) player::hold(); }

void tgPlayerStart(int msgId) {
    if (!g_tracks) g_tracks = (TgTrack*)allocBytes(sizeof(TgTrack) * MAX_TRACKS);
    if (!g_tracks) return;
    g_n = g_tg.view.tracks(g_tracks, MAX_TRACKS);
    g_cur = -1;
    g_token = 0;
    for (int i = 0; i < g_n; ++i) if (g_tracks[i].id == msgId) g_cur = i;
    player::setStep(step);
    player::setSpeed(SPEEDS[g_speedIdx]);
}

void tgPlayerStartList(const TgTrack* list, int n, int cur) {
    if (!g_tracks) g_tracks = (TgTrack*)allocBytes(sizeof(TgTrack) * MAX_TRACKS);
    if (!g_tracks || n <= 0 || cur < 0 || cur >= n) return;
    // Список длиннее полосы: оставляю окно вокруг нажатого трека, чтобы он точно попал.
    int from = imax(0, imin(cur - MAX_TRACKS / 2, n - MAX_TRACKS));
    g_n = imin(n - from, MAX_TRACKS);
    for (int i = 0; i < g_n; ++i) g_tracks[i] = list[from + i];
    go(cur - from);
}

bool tgPlayerVisible() { return g_cur >= 0; }

void tgAudioWant(int msgId) { g_wanted = msgId; }
bool tgAudioWanted(int msgId) { return msgId && msgId == g_wanted; }

int tgPlayerMsgId(bool* loading) {
    if (loading) *loading = g_cur >= 0 && g_token != 0;
    return g_cur >= 0 && g_cur < g_n ? g_tracks[g_cur].id : 0;
}

bool tgPlayerFile(u64 token, u8* data, u32 size, bool ok) {
    if (!token || token != g_token) return false;
    g_token = 0;
    fs::Node* dir = tgDownloads();
    fs::Node* f = nullptr;
    if (ok && data && dir && writeAll(dir, g_tracks[g_cur].name, (const char*)data, (int)size))
        f = fs::find(dir, g_tracks[g_cur].name);
    if (data) freeBytes(data);
    if (f) playFile(f);
    else notify("Ывакграм", "Трек не скачался.", "app-telegram", N_WARN);
    return true;
}

void tgPlayerTick() {
    if (g_cur < 0 || g_token) return;
    // Играет уже не наше: музыку включили в Audias, полоса больше не нужна.
    if (!ours()) { g_cur = -1; repaintTelegram(); return; }
    if (!player::takeFinished()) return;
    if (g_repeat == R_ONE) { go(g_cur); return; }
    int i = nextIndex(1);
    if (i >= 0) go(i);
    else finishBar();
}

void tgPlayerPaint(Painter& p, Rect r) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    p.fill(r, t.sidebar);
    p.iconCentered("skip-back", 18, Rect(r.x + 4, r.y, BTN, r.h - 2), t.text);
    bool loading = g_token != 0;
    p.iconCentered(loading ? "hourglass" : player::paused() ? "play" : "pause", 20, Rect(r.x + 4 + BTN, r.y, BTN, r.h - 2), t.accent);
    p.iconCentered("skip-forward", 18, Rect(r.x + 4 + BTN * 2, r.y, BTN, r.h - 2), t.text);
    int right = r.right();
    p.iconCentered("x", 18, Rect(right - BTN, r.y, BTN, r.h - 2), t.textDim);
    char sp[8];
    int pct = SPEEDS[g_speedIdx];
    tgvNum(pct / 100, sp);
    if (pct % 100) { int k = (int)strlen(sp); sp[k++] = ','; sp[k++] = (char)('0' + pct / 10 % 10); if (pct % 10) sp[k++] = (char)('0' + pct % 10); sp[k] = 0; }
    tgvCopy(sp + strlen(sp), "x", 2);
    p.textIn(Rect(right - BTN * 2 - 8, r.y, BTN + 8, r.h - 2), sp, F.small, pct != 100 ? t.accent : t.textDim, AL_CENTER | AL_VCENTER);
    p.iconCentered(g_repeat == R_ONE ? "repeat-1" : "repeat", 18, Rect(right - BTN * 3 - 8, r.y, BTN, r.h - 2), g_repeat ? t.accent : t.textDim);
    p.iconCentered("shuffle", 18, Rect(right - BTN * 4 - 8, r.y, BTN, r.h - 2), g_shuffle ? t.accent : t.textDim);
    paintVolume(p, Rect(right - BTN * 5 - 8, r.y, BTN, r.h - 2), t.textDim);

    u64 pos = player::posMs(), dur = player::durMs();
    char a[16], b[16], clock[36];
    tgvClock((int)(pos / 1000), a);
    tgvClock((int)(dur / 1000), b);
    tgvCopy(clock, a, sizeof(clock));
    tgvCopy(clock + strlen(clock), " / ", 8);
    tgvCopy(clock + strlen(clock), b, 16);
    Rect title(r.x + TITLE_LEFT, r.y, imax(0, r.w - TITLE_LEFT - BTN * 5 - 112), r.h - 2);
    if (g_cur >= 0) p.textIn(title, g_tracks[g_cur].title, F.bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    p.textIn(Rect(title.right() + 8, r.y, 96, r.h - 2), clock, F.small, t.textDim, AL_LEFT | AL_VCENTER);

    p.fill(Rect(r.x, r.bottom() - 2, r.w, 2), t.divider);
    if (dur) p.fill(Rect(r.x, r.bottom() - 2, (int)((u64)r.w * (pos < dur ? pos : dur) / dur), 2), t.accent);
}

void tgPlayerMouse(const MouseEvent& e, Rect r, Point screen) {
    int z = zoneAt(r, e.x, e.y);
    if (e.type == MOUSE_WHEEL && z == Z_VOLUME) {
        changeVolume(e.wheel > 0 ? VOL_STEP : -VOL_STEP);
        return;
    }
    bool seekDrag = e.type == MOUSE_MOVE && (e.buttons & BTN_LEFT) && z == Z_SEEK;
    if (seekDrag || (e.type == MOUSE_DOWN && e.button == BTN_LEFT && z == Z_SEEK)) {
        if (player::durMs()) player::seekMs(player::durMs() * (u64)iclamp(e.x - r.x, 0, r.w) / (u64)r.w);
        return;
    }
    if (e.type != MOUSE_DOWN || e.button != BTN_LEFT) return;
    switch (z) {
        case Z_PREV: step(-1); break;
        case Z_NEXT: step(1); break;
        case Z_PLAY: if (!g_token) player::pause(!player::paused()); break;
        case Z_VOLUME: audio::setMuted(!audio::muted()); saveVolume(); break;
        case Z_SHUFFLE: g_shuffle = !g_shuffle; break;
        case Z_REPEAT: g_repeat = (g_repeat + 1) % 3; break;
        case Z_SPEED:
            g_speedIdx = (g_speedIdx + 1) % (int)(sizeof(SPEEDS) / sizeof(SPEEDS[0]));
            player::setSpeed(SPEEDS[g_speedIdx]);
            break;
        case Z_CLOSE: finishBar(); break;
        case Z_TITLE: {
            TrackList* l = new TrackList();
            l->owner = tgWindow();
            l->moveTo(screen.x - (e.x - r.x) + TITLE_LEFT, screen.y - (e.y - r.y) + r.h);
            wm::add(l, true);
            break;
        }
        default: break;
    }
}
}
