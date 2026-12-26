// ЫвакОС - просмотр фото и видео прямо в Телеграме: одно окно на всё, листание по чату,
// поворот, масштаб колесом и сохранение, без похода в сторонний просмотрщик. Видео жило
// в отдельном окне со своими размерами, и рядом с фото это выглядело как две программы.
#include "applist.hpp"
#include "fileutil.hpp"
#include "tg_app.hpp"
#include "tg_view_util.hpp"
#include "../drivers/keyboard.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"
#include "../media/player.hpp"
#include "player.hpp"
#include "../ui/image.hpp"
#include "../ui/wm.hpp"

namespace yvak::desk {
using namespace tg;
namespace {
constexpr int MAX_PHOTOS = 400, FOOT_H = 68, ARROW_W = 72, TOOL = 44;
constexpr int SEEK_LEFT = 64, SEEK_RIGHT = 150, SKIP_MS = 5000, FRAME_TIMER_MS = 16, BAR_REDRAW_MS = 500;
constexpr float MAX_ZOOM = 8, ZOOM_STEP = 1.25f;
const Color BACK = rgb(0x14171F), BAR = rgb(0x1E222C), TEXT = rgb(0xF2F0EA), DIM = rgb(0xA6ABB8), TRACK = rgb(0x343A47);

class PhotoWin;
PhotoWin* g_win = nullptr;

void scopyTo(char* d, const char* s, int cap) { int i = 0; for (; s && s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

class PhotoWin : public Window {
public:
    PhotoWin() : Window("Фото", 1120, 780, WF_DECOR | WF_RESIZE) {
        setIcon("image");
        list_ = (TgPhotoRef*)allocBytes(sizeof(TgPhotoRef) * MAX_PHOTOS);
        setTimer(FRAME_TIMER_MS);
    }
    ~PhotoWin() override {
        drop();
        delete mov_;
        if (list_) freeBytes(list_);
        g_win = nullptr;
    }
    Color background() const override { return BACK; }

    void openAt(int msgId) {
        n_ = list_ ? g_tg.view.photos(list_, MAX_PHOTOS) : 0;
        cur_ = -1;
        for (int i = 0; i < n_; ++i) if (list_[i].id == msgId) cur_ = i;
        if (cur_ >= 0) load();
    }

    // Из профиля приходит свой список: фото собеседника за всё время, а не то, что видно в ленте.
    void openList(const TgPhotoRef* refs, int n, int cur) {
        n_ = list_ ? imin(n, MAX_PHOTOS) : 0;
        for (int i = 0; i < n_; ++i) list_[i] = refs[i];
        cur_ = cur >= 0 && cur < n_ ? cur : -1;
        if (cur_ >= 0) load();
    }

    void playFile(fs::Node* f, int msgId) {
        n_ = list_ ? g_tg.view.photos(list_, MAX_PHOTOS) : 0;
        cur_ = -1;
        for (int i = 0; i < n_; ++i) if (list_[i].id == msgId) cur_ = i;
        dropMedia();
        // Трек в верхней полосе и звук видео идут в один поток: вместе они только кашу дают.
        player::stop();
        media::Source* s = media::fsrc::openNode(f);
        mov_ = s ? media::openVideo(s, f->name) : nullptr;
        state_ = mov_ ? 2 : 4;
        if (mov_) setTitle(f->name);
        invalidate();
    }

    void onTimer() override {
        if (!mov_) return;
        u64 now = wm::nowMs();
        if (mov_->pump(now) && !wm::presentVideo(this, mov_->frame(), videoRect())) invalidate(videoRect());
        if (now - lastBar_ > BAR_REDRAW_MS) { lastBar_ = now; invalidate(Rect(0, clientH() - FOOT_H, clientW(), FOOT_H)); }
    }

    bool fileDone(u64 token, u8* data, u32 size, bool ok) {
        if (token != fileToken_) return false;
        fileToken_ = 0;
        if (!ok || !data) { state_ = 3; if (data) freeBytes(data); invalidate(); return true; }
        tgCacheWrite(list_[cur_].file, data, size);
        keep(data, size);
        return true;
    }
    bool imageReady(u64 token, Surface& s, bool ok) {
        if (token != imgToken_) return false;
        imgToken_ = 0;
        state_ = ok ? 2 : 3;
        if (ok) img_ = s;
        invalidate();
        return true;
    }
    void progress(u64 token, int done, int total) {
        if (token != fileToken_) return;
        doneKb_ = done; totalKb_ = total;
        invalidate();
    }

    void paint(Painter& p) override {
        int w = clientW(), h = clientH();
        Rect area(0, 0, w, h - FOOT_H);
        p.fill(area, BACK);
        const Fonts& F = fonts();
        if (mov_) { if (mov_->frame().px) p.blitScaled(mov_->frame(), videoRect(), false); }
        else if (state_ == 2 && img_.px) paintImage(p, area);
        else if (state_ == 3) p.textIn(area, "Не удалось загрузить фото", F.body, DIM, AL_CENTER | AL_VCENTER);
        else if (state_ == 4) p.textIn(area, "Это видео не открывается", F.body, DIM, AL_CENTER | AL_VCENTER);
        else {
            p.textIn(area, "Загружается", F.body, DIM, AL_CENTER | AL_VCENTER);
            if (totalKb_ > 0) {
                Rect track(w / 2 - 120, h / 2 + 8 - FOOT_H / 2, 240, 4);
                p.fillRound(track, 2, rgb(0x343A47));
                p.fillRound(Rect(track.x, track.y, track.w * doneKb_ / imax(totalKb_, 1), 4), 2, TEXT);
            }
        }
        if (cur_ > 0) arrow(p, Rect(0, 0, ARROW_W, h - FOOT_H), "chevron-left", hover_ == 1);
        if (cur_ >= 0 && cur_ + 1 < n_) arrow(p, Rect(w - ARROW_W, 0, ARROW_W, h - FOOT_H), "chevron-right", hover_ == 2);
        if (mov_) paintVideoBar(p, Rect(0, h - FOOT_H, w, FOOT_H));
        else paintFoot(p, Rect(0, h - FOOT_H, w, FOOT_H));
    }

    void onMouse(const MouseEvent& e) override {
        int zone = zoneAt(e.x, e.y);
        if (zone != hover_) { hover_ = zone; invalidate(); }
        if (mov_ && videoMouse(e, zone)) return;
        if (e.type == MOUSE_WHEEL) { zoomAt(e.wheel > 0 ? ZOOM_STEP : 1 / ZOOM_STEP, e.x, e.y); return; }
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
            if (zone == 1) step(-1);
            else if (zone == 2) step(1);
            else if (zone == 3) saveCopy();
            else if (zone == 4) rotate();
            else if (zone == 5) copyImage();
            else if (zoom_ > 1) { dragging_ = true; dragX_ = e.x; dragY_ = e.y; }
            return;
        }
        if (e.type == MOUSE_UP) dragging_ = false;
        if (e.type == MOUSE_MOVE && dragging_) {
            panX_ += e.x - dragX_; panY_ += e.y - dragY_;
            dragX_ = e.x; dragY_ = e.y;
            invalidate();
        }
    }

    bool onKey(const KeyEvent& e) override {
        if (!e.down) return false;
        switch (e.key) {
            case keyboard::K_LEFT: if (mov_) skip(-SKIP_MS); else step(-1); return true;
            case keyboard::K_RIGHT: if (mov_) skip(SKIP_MS); else step(1); return true;
            case keyboard::K_ESC: close(); return true;
            case ' ': if (mov_) toggle(); return mov_ != nullptr;
            default: return false;
        }
    }

private:
    TgPhotoRef* list_ = nullptr;
    int n_ = 0, cur_ = -1, state_ = 0, hover_ = 0;
    int doneKb_ = 0, totalKb_ = 0;
    u64 fileToken_ = 0, imgToken_ = 0;
    Surface img_;
    u8* bytes_ = nullptr;
    u32 nbytes_ = 0;
    float zoom_ = 1;
    int panX_ = 0, panY_ = 0, dragX_ = 0, dragY_ = 0;
    bool dragging_ = false, seeking_ = false;
    media::Player* mov_ = nullptr;
    u64 lastBar_ = 0;

    void dropMedia() {
        delete mov_;
        mov_ = nullptr;
        seeking_ = false;
        drop();
    }

    Rect seekRect() const { return Rect(SEEK_LEFT, clientH() - FOOT_H / 2 - 2, imax(10, clientW() - SEEK_LEFT - SEEK_RIGHT), 4); }
    Rect videoRect() const {
        int w = clientW(), h = imax(1, clientH() - FOOT_H);
        if (!mov_ || !mov_->width() || !mov_->height()) return Rect(0, 0, w, h);
        int vw = mov_->width(), vh = mov_->height();
        int sw = w, sh = (int)((i64)vh * w / vw);
        if (sh > h) { sh = h; sw = (int)((i64)vw * h / vh); }
        return Rect((w - sw) / 2, (h - sh) / 2, sw, sh);
    }
    void seekTo(int x) {
        Rect sr = seekRect();
        u64 dur = mov_->durationMs();
        if (dur) mov_->seekMs(dur * (u64)iclamp(x - sr.x, 0, sr.w) / (u64)sr.w);
        invalidate();
    }
    void skip(int ms) {
        u64 pos = mov_->posMs();
        mov_->seekMs(ms < 0 && pos < (u64)-ms ? 0 : (u64)((i64)pos + ms));
    }
    void toggle() {
        if (mov_->ended()) mov_->seekMs(0);
        mov_->pause(!mov_->paused());
        invalidate();
    }
    bool videoMouse(const MouseEvent& e, int zone) {
        Rect hit = seekRect();
        hit.y -= 12; hit.h += 24;
        bool down = e.type == MOUSE_DOWN && e.button == BTN_LEFT;
        if (e.type == MOUSE_WHEEL) return true;
        if (e.type == MOUSE_UP) seeking_ = false;
        if (e.type == MOUSE_MOVE && seeking_) { seekTo(e.x); return true; }
        if (!down) return false;
        if (hit.contains(e.x, e.y)) { seeking_ = true; seekTo(e.x); return true; }
        if (zone == 1) step(-1);
        else if (zone == 2) step(1);
        else toggle();
        return true;
    }
    void paintVideoBar(Painter& p, Rect bar) {
        p.fill(bar, BAR);
        bool playing = !mov_->paused() && !mov_->ended();
        p.iconCentered(playing ? "pause" : "play", 24, Rect(10, bar.y, 44, FOOT_H), TEXT);
        u64 pos = mov_->posMs(), dur = mov_->durationMs();
        Rect sr = seekRect();
        p.fillRound(sr, 2, TRACK);
        if (dur) p.fillRound(Rect(sr.x, sr.y, (int)((u64)sr.w * (pos < dur ? pos : dur) / dur), sr.h), 2, TEXT);
        char a[16], b[16], line[36];
        tgvClock((int)(pos / 1000), a);
        tgvClock((int)(dur / 1000), b);
        tgvCopy(line, a, sizeof(line));
        tgvCopy(line + strlen(line), " / ", 8);
        tgvCopy(line + strlen(line), b, 16);
        p.textIn(Rect(bar.w - SEEK_RIGHT + 12, bar.y, SEEK_RIGHT - 16, FOOT_H), line, fonts().small, DIM, AL_LEFT | AL_VCENTER);
    }

    void drop() {
        img_.release();
        img_ = Surface{};
        if (bytes_) freeBytes(bytes_);
        bytes_ = nullptr;
        nbytes_ = 0;
    }

    void keep(u8* data, u32 size) {
        // Байты держим для "Сохранить": пережимать ради этого фото незачем.
        bytes_ = (u8*)allocBytes(size);
        if (bytes_) { memcpy(bytes_, data, size); nbytes_ = size; }
        imgToken_ = tgvNextToken();
        state_ = 1;
        if (!tgDecode(imgToken_, data, size, 0, 0)) state_ = 3;
        invalidate();
    }

    void load() {
        dropMedia();
        state_ = 1;
        setTitle(list_[cur_].video ? "Видео" : "Фото");
        // Видео весит слишком много для памяти: оно скачивается в Загрузки и вернётся через playFile.
        if (list_[cur_].video) { g_tg.view.openVideo(list_[cur_].id); invalidate(); return; }
        zoom_ = 1; panX_ = panY_ = 0;
        doneKb_ = totalKb_ = 0;
        fileToken_ = imgToken_ = 0;
        u8* data = nullptr;
        u32 size = 0;
        if (tgCacheRead(list_[cur_].file, data, size)) { keep(data, size); return; }
        fileToken_ = tgvNextToken();
        totalKb_ = (int)(list_[cur_].file.size >> 10);
        download(fileToken_, list_[cur_].file);
        invalidate();
    }

    void step(int d) {
        int next = cur_ + d;
        if (next < 0 || next >= n_) return;
        cur_ = next;
        load();
    }

    Rect fit(Rect area) const {
        float s = fminf_((float)area.w / (float)img_.w, (float)area.h / (float)img_.h);
        if (s > 1) s = 1;
        s *= zoom_;
        int w = imax(1, (int)((float)img_.w * s)), h = imax(1, (int)((float)img_.h * s));
        return Rect(area.x + (area.w - w) / 2 + panX_, area.y + (area.h - h) / 2 + panY_, w, h);
    }

    void paintImage(Painter& p, Rect area) {
        Painter::State st = p.save();
        p.clipRect(area);
        p.blitScaled(img_, fit(area), true);
        p.restore(st);
    }

    void arrow(Painter& p, Rect r, const char* icon, bool hot) {
        if (hot) p.fill(r, withAlpha(rgb(0xFFFFFF), 18));
        p.iconCentered(icon, 30, r, hot ? TEXT : DIM);
    }

    Rect tool(int i) const { return Rect(clientW() - (i + 1) * (TOOL + 6) - 10, clientH() - FOOT_H + (FOOT_H - TOOL) / 2, TOOL, TOOL); }

    void paintFoot(Painter& p, Rect r) {
        const Fonts& F = fonts();
        p.fill(r, BAR);
        if (cur_ < 0) return;
        const TgPhotoRef& m = list_[cur_];
        char line[64];
        scopyTo(line, m.video ? "Видео " : "Фото ", sizeof(line));
        tgvNum(cur_ + 1, line + strlen(line));
        scopyTo(line + strlen(line), " из ", 16);
        tgvNum(n_, line + strlen(line));
        p.textIn(Rect(r.x + 18, r.y + 12, 280, 22), line, F.bodySemi, TEXT, AL_LEFT | AL_VCENTER);
        char who[120], day[16];
        scopyTo(who, m.from, sizeof(who));
        tgDateShort(m.date, day, sizeof(day));
        if (who[0]) scopyTo(who + strlen(who), ", ", 8);
        scopyTo(who + strlen(who), day, 20);
        p.textIn(Rect(r.x + 18, r.y + 36, 280, 20), who, F.small, DIM, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        int capX = r.x + 310, capW = tool(2).x - capX - 16;
        if (m.caption[0] && capW > 80)
            p.textIn(Rect(capX, r.y, capW, r.h), m.caption, F.body, TEXT, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        static const char* const ICONS[3] = { "download", "rotate-ccw", "copy" };
        for (int i = 0; i < 3; ++i) {
            Rect b = tool(i);
            if (hover_ == 3 + i) p.fillRound(b, 10, rgb(0x343A47));
            p.iconCentered(ICONS[i], 22, b, TEXT);
        }
    }

    int zoneAt(int x, int y) const {
        for (int i = 0; i < 3 && !mov_; ++i) if (tool(i).contains(x, y)) return 3 + i;
        if (y >= clientH() - FOOT_H) return 0;
        if (x < ARROW_W && cur_ > 0) return 1;
        if (x >= clientW() - ARROW_W && cur_ + 1 < n_) return 2;
        return 0;
    }

    void zoomAt(float k, int x, int y) {
        float z = zoom_ * k;
        if (z < 1) z = 1;
        if (z > MAX_ZOOM) z = MAX_ZOOM;
        Rect area(0, 0, clientW(), clientH() - FOOT_H);
        float cx = (float)(x - area.w / 2 - panX_), cy = (float)(y - area.h / 2 - panY_);
        float q = z / zoom_;
        panX_ += (int)(cx - cx * q);
        panY_ += (int)(cy - cy * q);
        zoom_ = z;
        if (z == 1) panX_ = panY_ = 0;
        invalidate();
    }

    void rotate() {
        if (state_ != 2) return;
        Surface r;
        if (!r.alloc(img_.h, img_.w)) return;
        for (int y = 0; y < img_.h; ++y) {
            const u32* s = img_.row(y);
            for (int x = 0; x < img_.w; ++x) r.row(img_.w - 1 - x)[y] = s[x];
        }
        img_.release();
        img_ = r;
        invalidate();
    }

    void saveCopy() {
        if (!bytes_ || cur_ < 0) return;
        fs::Node* dir = tgDownloads();
        char uniq[80];
        if (!dir) return;
        fs::downloadName(dir, "photo.jpg", uniq, sizeof(uniq));
        if (writeAll(dir, uniq, (const char*)bytes_, (int)nbytes_)) notify("Ывакграм", "Фото сохранено в Загрузки/yvaktelegram.", "app-telegram", N_OK);
        else notify("Ывакграм", "Не удалось сохранить фото.", "app-telegram", N_WARN);
    }

    void copyImage() {
        if (state_ != 2) return;
        Surface c;
        if (!c.alloc(img_.w, img_.h)) return;
        for (int y = 0; y < img_.h; ++y) memcpy(c.row(y), img_.row(y), (u64)img_.w * 4);
        clipboard::setImage(c);
        notify("Ывакграм", "Картинка скопирована.", "app-telegram", N_OK);
    }
};
}

void tgOpenPhoto(int msgId) {
    if (!g_win) {
        g_win = new PhotoWin();
        g_win->centerOn(tgWindow());
        wm::add(g_win, true);
    } else g_win->requestFocus();
    g_win->openAt(msgId);
}
void tgOpenPhotoList(const TgPhotoRef* refs, int n, int cur) {
    if (!g_win) {
        g_win = new PhotoWin();
        g_win->centerOn(tgWindow());
        wm::add(g_win, true);
    } else g_win->requestFocus();
    g_win->openList(refs, n, cur);
}
void tgOpenVideo(fs::Node* f, int msgId) {
    if (!g_win) {
        g_win = new PhotoWin();
        g_win->centerOn(tgWindow());
        wm::add(g_win, true);
    } else g_win->requestFocus();
    g_win->playFile(f, msgId);
}
bool tgPhotoFile(u64 token, u8* data, u32 size, bool ok) { return g_win && g_win->fileDone(token, data, size, ok); }
bool tgPhotoReady(u64 token, Surface& s, bool ok) { return g_win && g_win->imageReady(token, s, ok); }
void tgPhotoProgress(u64 token, int done, int total) { if (g_win) g_win->progress(token, done, total); }
}
