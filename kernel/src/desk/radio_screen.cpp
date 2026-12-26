// ЫвакОС - Радиоточка: ламповый приёмник вместо рабочего стола.
//
// На шкале стоят станции из ~/Радиостанции.txt или своя музыка. Стрелку тащат мышью или
// пальцем, крутят колесом, стрелками клавиатуры и ручкой. Пока стрелка едет, слышно эфир.
// Рисование в radio_art.cpp, приём в radio_stream.cpp.
#include "applist.hpp"
#include "fileutil.hpp"
#include "player.hpp"
#include "radio_art.hpp"
#include "radio_parse.hpp"
#include "radio_stream.hpp"
#include "../apps/shell.hpp"
#include "../audio/audio.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/rtc.hpp"
#include "../fs/mount.hpp"
#include "../lib/string.h"
#include "../media/media.hpp"
#include "../ui/locale.hpp"

namespace yvak::desk {
namespace {
using namespace radio;

const char STATIONS[] =
    "# Станции Радиоточки: название | адрес потока MP3. Порядок здесь - порядок на шкале.\n"
    "# Сохраните файл, и шкала обновится сама.\n"
    "Маяк | http://icecast.vgtrk.cdnvideo.ru/mayakfm_mp3_192kbps\n"
    "Вести ФМ | http://icecast.vgtrk.cdnvideo.ru/vestifm_mp3_192kbps\n"
    "Наше радио | http://nashe1.hostingradio.ru/nashe-128.mp3\n"
    "Rock FM | http://nashe1.hostingradio.ru/rock-128.mp3\n"
    "Радио Jazz | http://nashe1.hostingradio.ru/jazz-128.mp3\n"
    "Европа Плюс | http://ep128.hostingradio.ru:8030/ep128\n"
    "Шансон | http://chanson.hostingradio.ru:8041/chanson128.mp3\n"
    "Париж, FIP | http://icecast.radiofrance.fr/fip-midfi.mp3\n";

constexpr int MAX_TRACKS = 400, PAGE = 12, SCAN_DEPTH = 3;
constexpr int FRAME_MS = 33, IDLE_MS = 250;
constexpr Color CREAM = rgb(0xFFEBC2), AMBER = rgb(0xFFB84A), SOFT = rgb(0xCFA76A);

enum Key { K_RADIO, K_MUSIC, K_CINEMA, K_PICTURES, K_WEB, K_SLEEP };
struct KeyInfo { const char* icon; const char* label; const char* app; };
constexpr KeyInfo KEY[KEYS] = {
    { "radio", "Эфир", nullptr }, { "music", "Музыка", nullptr }, { "film", "Кино", "video" },
    { "image", "Фото", "photos" }, { "globe", "Интернет", "browser" }, { "moon", "Сон", nullptr },
};
enum Hit { HIT_NONE = -1, HIT_DIAL = 100, HIT_VOL = 101, HIT_TUNE = 102, HIT_NOW = 103 };

class RadioScreen : public Window {
public:
    RadioScreen()
        : Window("Радиоточка", wm::screenW(), wm::screenH(), WF_POPUP | WF_DESKTOP | WF_NOTASKBAR | WF_NOSHADOW | WF_NOMIN) {
        radius = 0;
        solidBg = true;
        setFrame(Rect(0, 0, wm::screenW(), wm::screenH()));
        loadStations();
        band_ = cfgInt("radio.band", 0) == 1 ? 1 : 0;
        if (band_) scanMusic();
        cur_ = iclamp(cfgInt(band_ ? "radio.track" : "radio.last", 0), 0, imax(0, count() - 1));
        pos_ = (float)(cur_ % PAGE);
        setTimer(IDLE_MS);
    }
    ~RadioScreen() override { base_.release(); off(); noise(0, 0); }

    Color background() const override { return rgb(0x24100A); }
    void onResize() override { base_.release(); invalidate(); }

    void paint(Painter& p) override {
        int k = p.pixelScale(), W = clientW(), H = clientH();
        if (!base_.px || base_.w != W * k || base_.h != H * k) {
            l_.set(W, H);
            base_.release();
            if (base_.alloc(W * k, H * k)) { base_.scale = k; paintCabinet(base_, l_); }
        }
        if (base_.px) p.blit(base_, 0, 0);
        if (p.visible(l_.glass)) { paintNow(p); paintScale(p); }
        paintVuSafe(p, 0); paintVuSafe(p, 1);
        if (p.visible(l_.eye)) paintEye(p, l_.eye, eye_, on());
        if (p.visible(l_.knob(0))) paintKnob(p, l_, 0, (float)audio::volume() / 100, hover_ == HIT_VOL);
        if (p.visible(l_.knob(1))) paintKnob(p, l_, 1, pageSize() > 1 ? pos_ / (float)(pageSize() - 1) : 0.5f, hover_ == HIT_TUNE);
        for (int i = 0; i < KEYS; ++i) {
            if (!p.visible(l_.key[i].inset(-6))) continue;
            bool lit = i == K_SLEEP ? sleepAt_ != 0 : i == band_ && on();
            char label[32];
            keyLabel(i, label, sizeof(label));
            paintKey(p, l_.key[i], KEY[i].icon, label, i == band_ || press_ == i, hover_ == i, lit);
        }
    }

    void onTimer() override {
        u64 now = wm::nowMs();
        if (now >= nextSlow_) { nextSlow_ = now + 1000; slowTick(now); }
        bool moving = moveNeedle(now);
        bool alive = meters();
        watchSource();
        setTimer(moving || alive || drag_ != HIT_NONE ? FRAME_MS : IDLE_MS);
    }

    void onMouse(const MouseEvent& e) override {
        int h = hit(e.x, e.y);
        if (e.type == MOUSE_LEAVE) h = HIT_NONE;
        if (e.type == MOUSE_WHEEL) {
            if (h == HIT_DIAL || h == HIT_TUNE) step(e.wheel > 0 ? 1 : -1);
            else setVol(audio::volume() + (e.wheel > 0 ? 4 : -4));
            return;
        }
        if (e.type == MOUSE_MOVE && drag_ != HIT_NONE) { dragTo(e.x, e.y); return; }
        if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) {
            if (h != hover_) { redraw(hover_); hover_ = h; redraw(h); }
            return;
        }
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
            requestFocus();
            if (h >= 0 && h < KEYS) { press_ = h; redraw(h); return; }
            if (h == HIT_NOW) { toggle(); return; }
            if (h == HIT_DIAL || h == HIT_VOL || h == HIT_TUNE) {
                drag_ = h;
                lastAngle_ = angleOf(h, e.x, e.y);
                if (h == HIT_DIAL) dragTo(e.x, e.y);
                setTimer(FRAME_MS);
            }
            return;
        }
        if (e.type != MOUSE_UP) return;
        if (press_ != HIT_NONE) { int k = press_; press_ = HIT_NONE; redraw(k); if (h == k) pressKey(k); return; }
        int was = drag_;
        drag_ = HIT_NONE;
        if ((was == HIT_DIAL || was == HIT_TUNE) && count()) select(page() * PAGE + nearest(), true);
    }

    int cursorAt(int x, int y) override { return hit(x, y) == HIT_NONE ? CUR_ARROW : CUR_HAND; }

    bool onKey(const KeyEvent& e) override {
        if (!e.down) return false;
        using namespace keyboard;
        switch (e.key) {
            case keyboard::K_LEFT: step(-1); return true;
            case keyboard::K_RIGHT: step(1); return true;
            case keyboard::K_UP: setVol(audio::volume() + 4); return true;
            case keyboard::K_DOWN: setVol(audio::volume() - 4); return true;
            case keyboard::K_ENTER: case ' ': toggle(); return true;
            default: break;
        }
        if (e.key >= '1' && e.key <= '0' + KEYS) { pressKey(e.key - '1'); return true; }
        return false;
    }

private:
    Layout l_;
    Surface base_;
    Station stations_[MAX_STATIONS];
    int nst_ = 0;
    fs::Node* tracks_[MAX_TRACKS];
    int ntr_ = 0;
    u64 fileSize_ = ~0ull;
    u32 fileTime_ = 0;
    int mounts_ = -1;
    int band_ = 0, cur_ = 0;
    float pos_ = 0;                  // где стрелка, в станциях от начала страницы
    bool wanted_ = false;            // включить, как только стрелка доедет
    bool musicOn_ = false;
    int hover_ = HIT_NONE, press_ = HIT_NONE, drag_ = HIT_NONE;
    float lastAngle_ = 0;
    float vu_[2] = { 0, 0 }, eye_ = 1;
    u64 nextSlow_ = 0, sleepAt_ = 0, moveAt_ = 0;
    int minute_ = -1, sleepLeft_ = 0;
    char title_[TITLE_CAP * 2] = "";
    char tag_[TITLE_CAP * 2] = "";
    State shown_ = ST_OFF;
    int shownBuf_ = 0;

    int count() const { return band_ ? ntr_ : nst_; }
    int page() const { return cur_ / PAGE; }
    int pageSize() const { return imax(0, imin(PAGE, count() - page() * PAGE)); }
    float stationX(float i) const {
        int n = imax(2, pageSize());
        float pad = (float)l_.scale.w * 0.055f;
        return (float)l_.scale.x + pad + ((float)l_.scale.w - pad * 2) * i / (float)(n - 1);
    }
    int nearest() const { return iclamp((int)(pos_ + 0.5f), 0, imax(0, pageSize() - 1)); }
    bool on() const { return band_ ? musicOn_ && player::active() && !player::paused() : state() != ST_OFF; }

    // ---------------------------------------------------------- списки

    static void homeFile(const char* name, char* out) {
        int k = 0;
        for (const char* s = shell::userHome(); *s && k < 150; ++s) out[k++] = *s;
        for (const char* s = name; *s && k < 199; ++s) out[k++] = *s;
        out[k] = 0;
    }

    bool loadStations() {
        char path[200];
        homeFile("/Радиостанции.txt", path);
        fs::Node* f = fs::resolve(path, nullptr);
        if (!f) f = fs::writePath(path, STATIONS, sizeof(STATIONS) - 1);
        u64 size = f && !f->isDir ? fs::sizeOf(f) : 0;
        u32 mt = f ? f->mtime : 0;
        if (size == fileSize_ && mt == fileTime_) return false;
        fileSize_ = size; fileTime_ = mt;
        nst_ = 0;
        char* t = size && size < (256u << 10) ? (char*)allocBytes(size) : nullptr;
        if (t) {
            i64 n = fs::readAt(f, 0, t, size);
            if (n > 0) nst_ = parseStations(t, (int)n, stations_, MAX_STATIONS);
            freeBytes(t);
        }
        return true;
    }

    void collect(fs::Node* d, int depth) {
        if (!d || !d->isDir || depth > SCAN_DEPTH) return;
        fs::list(d);
        for (fs::Node* c = d->firstChild; c && ntr_ < MAX_TRACKS; c = c->nextSibling) {
            if (c->name[0] == '.' || (c->flags & fs::NF_HIDDEN)) continue;
            if (c->isDir) collect(c, depth + 1);
            else if (media::isAudioName(c->name)) tracks_[ntr_++] = c;
        }
    }

    static int mountSum() {
        int s = 0;
        for (int i = 0; i < mount::count(); ++i) {
            const mount::Mounted* m = mount::at(i);
            if (m && m->used && m->removable) s = s * 31 + (int)m->gen + i + 1;
        }
        return s;
    }

    void scanMusic() {
        mounts_ = mountSum();
        ntr_ = 0;
        collect(userDir("Музыка"), 0);
        collect(fs::lookup("/Музыка", nullptr), 0);
        for (int i = 0; i < mount::count(); ++i) {
            const mount::Mounted* m = mount::at(i);
            if (m && m->used && m->removable && m->root) collect(m->root, 1);
        }
    }

    // Имя для шкалы: у файла без расширения.
    void nameOf(int i, char* out, int cap) const {
        const char* s = band_ ? tracks_[i]->name : stations_[i].name;
        int n = (int)strlen(s), e = n;
        if (band_) { while (e > 0 && s[e - 1] != '.') --e; e = e > 1 ? e - 1 : n; }
        copyPart(out, cap, s, s + e);
    }

    // ---------------------------------------------------------- управление

    void setBand(int b) {
        if (b == band_) { toggle(); return; }
        silence();
        band_ = b;
        setCfgInt("radio.band", b);
        if (b) scanMusic();
        cur_ = iclamp(cfgInt(b ? "radio.track" : "radio.last", 0), 0, imax(0, count() - 1));
        invalidate();
        if (count()) select(cur_, true);
    }

    void select(int i, bool play) {
        if (i < 0 || i >= count()) return;
        bool turned = i / PAGE != page();
        cur_ = i;
        if (turned) pos_ = i % PAGE ? (float)(pageSize() - 1) : 0;
        if (play && !band_) off();
        wanted_ = play;
        moveAt_ = wm::nowMs();
        setCfgInt(band_ ? "radio.track" : "radio.last", i);
        title_[0] = tag_[0] = 0;
        invalidate(l_.glass);
        redraw(band_);
        setTimer(FRAME_MS);
    }

    void step(int d) { if (count()) select((cur_ + d + count()) % count(), true); }

    void toggle() {
        if (!count()) return;
        if (!on()) {
            if (band_ && musicOn_ && player::paused()) { player::pause(false); invalidate(l_.glass); setTimer(FRAME_MS); return; }
            select(cur_, true);
            return;
        }
        if (band_) player::pause(true); else off();
        invalidate();
    }

    void silence() {
        off();
        noise(0, 0);
        wanted_ = false;
        if (musicOn_) player::stop();
        musicOn_ = false;
    }

    void start() {
        wanted_ = false;
        if (!band_) { if (player::active()) player::pause(true); tune(stations_[cur_].url); return; }
        fs::Node* f = tracks_[cur_];
        musicOn_ = player::play(f);
        if (!musicOn_) { copyPart(tag_, sizeof(tag_), player::lastError(), player::lastError() + strlen(player::lastError())); invalidate(l_.glass); return; }
        media::Source* s = media::fsrc::openNode(f);
        media::Tags* t = new media::Tags();
        if (s && t && media::readTags(s, f->name, *t, false) && t->title[0]) {
            int k = 0;
            auto put = [&](const char* q) { while (*q && k < (int)sizeof(tag_) - 1) tag_[k++] = *q++; };
            put(t->title);
            if (t->artist[0]) { put(", "); put(t->artist); }
            tag_[k] = 0;
        }
        delete t;
        delete s;
        invalidate(l_.glass);
    }

    void pressKey(int k) {
        if (k == K_RADIO || k == K_MUSIC) { setBand(k); return; }
        if (k == K_SLEEP) {
            static const int MIN[] = { 0, 15, 30, 60, 90 };
            int i = 0;
            while (i < 4 && sleepLeft_ > MIN[i]) ++i;
            sleepLeft_ = sleepAt_ && i == 4 ? 0 : MIN[sleepAt_ ? i + 1 : 1];
            sleepAt_ = sleepLeft_ ? wm::nowMs() + (u64)sleepLeft_ * 60000 : 0;
            redraw(k);
            return;
        }
        if (k == K_CINEMA) { silence(); invalidate(); }
        launch(KEY[k].app);
    }

    void keyLabel(int i, char* out, int cap) const {
        int k = 0;
        for (const char* s = ui::locale::tr(KEY[i].label); *s && k < cap - 12; ++s) out[k++] = *s;
        if (i == K_SLEEP && sleepAt_) {
            out[k++] = ' ';
            if (sleepLeft_ >= 10) out[k++] = (char)('0' + sleepLeft_ / 10);
            out[k++] = (char)('0' + sleepLeft_ % 10);
        }
        out[k] = 0;
    }

    void setVol(int v) {
        audio::setMuted(false);
        audio::setVolume(iclamp(v, 0, 100));
        saveVolume();
        taskbarChanged();
        redraw(HIT_VOL);
    }

    float angleOf(int knob, int x, int y) const {
        int i = knob == HIT_VOL ? 0 : 1;
        return atan2f_((float)(y - l_.knobY), (float)(x - l_.knobX[i]));
    }

    void dragTo(int x, int y) {
        if (drag_ == HIT_DIAL) {
            float a = stationX(0), b = stationX((float)imax(1, pageSize() - 1));
            pos_ = ((float)x - a) / (b - a) * (float)imax(1, pageSize() - 1);
            clampPos();
        } else {
            float a = angleOf(drag_, x, y), d = a - lastAngle_;
            if (d > 3.14159f) d -= 6.28318f;
            if (d < -3.14159f) d += 6.28318f;
            lastAngle_ = a;
            d /= 6.28318f * DIAL_SWEEP;
            if (drag_ == HIT_VOL) { volTurn_ += d * 100; int whole = (int)volTurn_; if (whole) { volTurn_ -= (float)whole; setVol(audio::volume() + whole); } return; }
            pos_ += d * (float)imax(1, pageSize() - 1);
            clampPos();
        }
        if (!band_ && state() != ST_OFF) off();
        invalidate(l_.glass);
        redraw(HIT_TUNE);
    }
    float volTurn_ = 0;
    void clampPos() { float m = (float)imax(0, pageSize() - 1); pos_ = pos_ < 0 ? 0 : pos_ > m ? m : pos_; }

    // ---------------------------------------------------------- время

    void slowTick(u64 now) {
        rtc::DateTime d = rtc::local();
        if (d.minute != minute_) { minute_ = d.minute; invalidate(l_.glass); }
        if (sleepAt_) {
            int left = now >= sleepAt_ ? 0 : (int)((sleepAt_ - now + 59999) / 60000);
            if (!left) { silence(); sleepAt_ = 0; invalidate(); }
            if (left != sleepLeft_) { sleepLeft_ = left; redraw(K_SLEEP); }
        }
        if (!band_ && drag_ == HIT_NONE && loadStations()) { cur_ = iclamp(cur_, 0, imax(0, nst_ - 1)); invalidate(); }
        if (band_ && mountSum() != mounts_) {
            // Флешку вынули или вставили: список заново, играющий трек остаётся под стрелкой.
            fs::Node* f = musicOn_ ? player::current() : nullptr;
            scanMusic();
            cur_ = iclamp(cur_, 0, imax(0, ntr_ - 1));
            for (int i = 0; i < ntr_; ++i) if (tracks_[i] == f) cur_ = i;
            pos_ = (float)(cur_ % PAGE);
            invalidate();
        }
    }

    // Стрелка едет к станции, рядом с ней шипение стихает, а свист биений падает до нуля.
    bool moveNeedle(u64) {
        bool held = drag_ == HIT_DIAL || drag_ == HIT_TUNE;
        float goal = (float)(cur_ % PAGE), d = goal - pos_;
        if (!held && (d > 0.004f || d < -0.004f)) {
            float s = d * 0.16f, least = 0.012f;
            if (s > 0 && s < least) s = least;
            if (s < 0 && s > -least) s = -least;
            pos_ = (s > 0 ? pos_ + s > goal : pos_ + s < goal) ? goal : pos_ + s;
            invalidate(l_.glass);
            redraw(HIT_TUNE);
        } else if (!held) pos_ = goal;
        bool moving = held || pos_ != goal;
        if (!moving && wanted_) start();
        bool searching = !band_ && (moving ? held || wanted_ : state() == ST_CONNECT || state() == ST_BUFFER || state() == ST_ERROR);
        if (searching) {
            float off_ = pos_ - (float)nearest();
            if (off_ < 0) off_ = -off_;
            int wh = moving && off_ > 0.03f && off_ < 0.42f ? 120 + (int)(off_ * 5200) : 0;
            noise(moving ? 30 + (int)(off_ * 120) : 16, wh);
        } else noise(0, 0);
        return moving || searching;
    }

    bool meters() {
        static i16 pcm[1024];
        bool playing = band_ ? on() : state() == ST_PLAY;
        float peak[2] = { 0, 0 };
        if (playing) {
            audio::streamScope(pcm, 1024);
            // Микшер отдаёт моно: левый прибор показывает среднюю силу, правый пики.
            i64 sum = 0; int top = 0;
            for (i16 v : pcm) { int a = v < 0 ? -v : v; sum += a; if (a > top) top = a; }
            peak[0] = sqrtf_((float)sum / 1024 / 32768 * 3.2f);
            peak[1] = sqrtf_((float)top / 32768) * 0.95f;
        }
        bool alive = playing;
        for (int i = 0; i < 2; ++i) {
            float d = peak[i] - vu_[i];
            float v = vu_[i] + d * (d > 0 ? 0.35f : 0.10f);
            if (v < 0.002f) v = 0;
            if (v != vu_[i]) { vu_[i] = v; invalidate(l_.vu[i]); alive = true; }
        }
        float off_ = pos_ - (float)nearest();
        if (off_ < 0) off_ = -off_;
        State s = state();
        float want = playing ? 0.05f + vu_[1] * 0.16f : s == ST_BUFFER ? 0.35f : 0.6f + off_ * 0.8f;
        float e = eye_ + (want - eye_) * 0.25f;
        if (e - eye_ > 0.003f || eye_ - e > 0.003f) { eye_ = e; invalidate(l_.eye); alive = true; }
        return alive;
    }

    void watchSource() {
        State s = band_ ? ST_OFF : state();
        int b = s == ST_BUFFER ? buffered() / 10 : 0;
        if (s != shown_ || b != shownBuf_) {
            shown_ = s; shownBuf_ = b;
            invalidate(l_.glass); invalidate(l_.eye); redraw(band_);
        }
        if (s == ST_PLAY) {
            char t[sizeof(title_)];
            radio::title(t, sizeof(t));
            if (strcmp(t, title_)) { memcpy(title_, t, sizeof(t)); invalidate(l_.glass); }
            // Музыку включили в другой программе: приёмник уступает.
            if (player::active() && !player::paused()) { off(); invalidate(); }
        }
        if (band_ && musicOn_) {
            if (player::takeFinished()) { musicOn_ = false; step(1); }
            else if (player::current() != tracks_[cur_] && !wanted_ && pos_ == (float)(cur_ % PAGE)) { musicOn_ = false; invalidate(); }
        }
    }

    // ---------------------------------------------------------- рисование

    int hit(int x, int y) const {
        for (int i = 0; i < KEYS; ++i) if (l_.key[i].contains(x, y)) return i;
        for (int i = 0; i < 2; ++i) {
            int dx = x - l_.knobX[i], dy = y - l_.knobY;
            if (dx * dx + dy * dy <= l_.knobR * l_.knobR) return i ? HIT_TUNE : HIT_VOL;
        }
        if (l_.scale.inset(-10).contains(x, y)) return count() ? HIT_DIAL : HIT_NONE;
        if (l_.glass.contains(x, y)) return count() ? HIT_NOW : HIT_NONE;
        return HIT_NONE;
    }

    void redraw(int h) {
        if (h >= 0 && h < KEYS) invalidate(l_.key[h].inset(-6));
        else if (h == HIT_VOL) invalidate(l_.knob(0).inset(-4));
        else if (h == HIT_TUNE) invalidate(l_.knob(1).inset(-4));
    }

    void paintVuSafe(Painter& p, int i) { if (p.visible(l_.vu[i])) paintVu(p, l_.vu[i], vu_[i]); }

    // Верх стекла: что играет и который час.
    void paintNow(Painter& p) {
        Rect g = l_.glass;
        int x = l_.scale.x, top = g.y + g.h * 7 / 100;
        rtc::DateTime d = rtc::local();
        char hm[6] = { (char)('0' + d.hour / 10), (char)('0' + d.hour % 10), ':', (char)('0' + d.minute / 10), (char)('0' + d.minute % 10), 0 };
        const Face* big = font((int)(64 * l_.u), 800);
        int cw = textWidth(big, hm) + 10;
        p.textIn(Rect(l_.scale.right() - cw, top, cw, g.h * 19 / 100), hm, big, AMBER, AL_RIGHT | AL_VCENTER);
        int w = l_.scale.w - cw - 40;
        char name[96] = "";
        if (count()) nameOf(cur_, name, sizeof(name));
        const char* head = name;
        if (!count()) head = band_ ? "Музыки пока нет" : "Станций пока нет";
        p.textIn(Rect(x, top, w, g.h * 19 / 100), head, big, CREAM, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);

        const char* sub = "";
        State s = state();
        if (!count()) sub = band_ ? "Положите MP3 или FLAC в папку Музыка или вставьте флешку" : "Впишите их в файл Радиостанции.txt в домашней папке";
        else if (band_) sub = tag_[0] ? tag_ : on() ? "Играет" : "Нажмите сюда, чтобы включить";
        else if (s == ST_ERROR) sub = error();
        else if (s == ST_CONNECT) sub = "Ловлю волну";
        else if (s == ST_BUFFER) sub = "Поймал, лампы греются";
        else if (s == ST_PLAY) sub = title_[0] ? title_ : "Прямой эфир";
        else sub = "Поверните ручку или нажмите на станцию";
        p.textIn(Rect(x, top + g.h * 20 / 100, l_.scale.w - 180, g.h * 12 / 100), sub, font((int)(28 * l_.u), SEMIBOLD),
                 s == ST_ERROR && !band_ ? rgb(0xFF8A6A) : AMBER, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (!band_ && s == ST_PLAY && kbps()) {
            char b[24]; int k = 0, v = kbps();
            char t[8]; int m = 0;
            do { t[m++] = (char)('0' + v % 10); v /= 10; } while (v && m < 6);
            while (m) b[k++] = t[--m];
            for (const char* q = ui::locale::part(" кбит/с"); *q && k < 23; ++q) b[k++] = *q;
            b[k] = 0;
            p.textIn(Rect(l_.scale.right() - 170, top + g.h * 20 / 100, 170, g.h * 12 / 100), b, font((int)(18 * l_.u), MEDIUM), SOFT, AL_RIGHT | AL_VCENTER);
        }
    }

    void paintScale(Painter& p) {
        Rect c = l_.scale;
        int n = pageSize(), first = page() * PAGE;
        const Face* f = font(imax(13, (int)(24 * l_.u)), BOLD);
        // Имена в три яруса: соседние не толкаются.
        int rows = n > 8 ? 3 : 2, rowH = c.h * 62 / 100 / rows, slot = n > 1 ? (int)(stationX(1) - stationX(0)) : c.w;
        for (int i = 0; i < n; ++i) {
            int x = (int)stationX((float)i), y = c.y + c.h * 19 / 100 + (i % rows) * rowH;
            float d = pos_ - (float)i;
            if (d < 0) d = -d;
            Color col = d < 0.5f ? mix(rgb(0xFFF6DC), rgb(0xE2A650), (u32)(d * 2 * 255)) : rgb(0xE2A650);
            char name[96];
            nameOf(first + i, name, sizeof(name));
            int w = imin(textWidth(f, name) + 4, slot * rows - 14);
            int tx = iclamp(x - w / 2, c.x, c.right() - w);
            p.fillCircle((float)x, (float)(y + 4), 3.5f * l_.u + 1, col);
            p.textIn(Rect(tx, y + 8, w, rowH - 10), name, f, col, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
        }
        if (count() > PAGE) {
            char b[32]; int k = 0;
            auto num = [&](int v) { char t[8]; int m = 0; do { t[m++] = (char)('0' + v % 10); v /= 10; } while (v); while (m) b[k++] = t[--m]; };
            num(cur_ + 1); b[k++] = ' '; b[k++] = '/'; b[k++] = ' '; num(count()); b[k] = 0;
            p.textIn(Rect(c.right() - 160, c.bottom() - (int)(48 * l_.u), 156, 24), b, font(16, MEDIUM), SOFT, AL_RIGHT | AL_VCENTER);
        }
        if (n) paintNeedle(p, l_, stationX(pos_));
    }
};

Window* g_radio = nullptr;
}

void radioScreenCreate() {
    if (g_radio) return;
    g_radio = new RadioScreen();
    wm::add(g_radio, false);
}
}
