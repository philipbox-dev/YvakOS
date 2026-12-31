// ЫвакОС - "Новый год": кнопка, которая ждёт 23:40, проба заранее и сам показ на всех экранах.
//
// Время берётся из часов в UTC плюс три часа: часовой пояс компьютера не важен. За минуту до
// полуночи счёт отвязывается от часов, чтобы сверка по сети не дёрнула кадр и музыку.
#include "applist.hpp"
#include "newyear.hpp"
#include "newyear_show.hpp"
#include "settings_pages.hpp"
#include "../audio/mixer.hpp"
#include "../framebuffer.hpp"
#include "../drivers/hda.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/rtc.hpp"
#include "../lib/klog.hpp"
#include "../lib/new.hpp"
#include "../lib/string.h"
#include "../media/media.hpp"
#include "../net/ntp.hpp"
#include "../sched/sched.hpp"
#include "../ui/locale.hpp"
#include "../ui/parallel.hpp"

extern "C" {
extern const yvak::u8 yvak_newyear_start[], yvak_newyear_end[], yvak_newyear_mp3_start[], yvak_newyear_mp3_end[];
}

namespace yvak::desk {
namespace {
using newyear::Pack;
using newyear::Show;
using newyear::Target;

constexpr u32 RATE = 48000, TRACK_S = 176;
constexpr double LEAD = newyear::LEAD_S, TAIL = 3600;       // показ идёт ещё час, дальше сам закрывается
constexpr double FREEZE = -60;                              // с этого места часы больше не слушаем
constexpr int FRAME_MS = 12, MAX_SCREENS = 6;
constexpr u64 SETTLE_MS = 15000;
constexpr double REFIT = -600;                              // за десять минут меряем скорость ещё раз

Pack g_pack;
bool g_packOk = false;

// --- время ---------------------------------------------------------------

i64 midnightMs() {
    static const i64 at = (i64)rtc::toEpoch(rtc::DateTime{ 2026, 12, 31, 21, 0, 0, 0 }) * 1000;
    return at;
}
double clockT() { return (double)((i64)rtc::utcMs() - midnightMs() + cfgInt("ny.fixMs", 0)) / 1000.0; }

enum Mode { OFF, REAL, TEST, FAST };
Mode g_mode = OFF;
bool g_dismissed = false;                                   // закрыли руками: сам больше не откроется
double g_base = 0;                                          // для REAL после отвязки и для проб
bool g_frozen = false;

double nowT() {
    const double ms = (double)wm::nowMs() / 1000.0;
    if (g_mode == REAL) {
        if (g_frozen) return ms + g_base;
        const double t = clockT();
        if (t >= FREEZE) { g_frozen = true; g_base = t - ms; klog::f("новый год: до полуночи %d мс, дальше свой счёт\n", (int)(-t * 1000)); }
        return t;
    }
    return g_mode == FAST ? newyear::fastTime(ms - g_base) : ms + g_base;
}

// --- музыка --------------------------------------------------------------

class MemSource : public media::Source {
public:
    i64 readAt(u64 off, void* buf, u64 len) override {
        const u64 n = size();
        if (off >= n) return 0;
        if (len > n - off) len = n - off;
        memcpy(buf, yvak_newyear_mp3_start + off, len);
        return (i64)len;
    }
    u64 size() override { return (u64)(yvak_newyear_mp3_end - yvak_newyear_mp3_start); }
};

i16* volatile g_pcm = nullptr;
u32 g_frames = 0;                                           // публикуем вместе с точкой удара
u32 g_hit = 0;
bool g_decoding = false;
int g_voice = -1;

void decodeThread() {
    static MemSource src;
    media::Decoder* d = media::open(&src, "newyear.mp3");
    const u32 cap = RATE * TRACK_S;
    if (!d || d->rate != RATE || d->channels != 2) klog::f("новый год: музыка не разбирается\n");
    else {
        i16* const pcm = g_pcm;
        u32 n = 0;
        while (n + 4096 < cap) {
            const int got = d->decode(pcm + (u64)n * 2, 4096);
            if (got <= 0) break;
            n += (u32)got;
        }
        // Где на самом деле бьёт бас: первый громкий отсчёт после тишины перед полуночью.
        u32 hit = 0;
        for (u32 i = RATE * 343 / 10; i < n && !hit; ++i) if (pcm[i * 2] > 9000 || pcm[i * 2] < -9000) hit = i;
        // Разные декодеры по-разному обрезают задержку MP3. Берём удар в самом PCM.
        if (hit && hit < RATE * 35) g_hit = hit;
        __atomic_store_n(&g_frames, n, __ATOMIC_RELEASE);
        klog::f("новый год: музыка готова, %u с, удар на %u мс\n", n / RATE, (u32)((u64)hit * 1000 / RATE));
    }
    delete d;
    for (;;) sched::nap(60000);
}
void prepareMusic() {
    if (g_decoding) return;
    g_pcm = (i16*)allocBytes((u64)RATE * TRACK_S * 4);
    if (!g_pcm) { klog::f("новый год: нет памяти под музыку\n"); return; }
    g_decoding = true;
    if (sched::create(decodeThread, 256 * 1024) < 0) {
        freeBytes(g_pcm); g_pcm = nullptr; g_decoding = false;
        klog::f("новый год: поток не завёлся\n");
    }
}
void stopMusic() {
    if (g_voice >= 0) audio::mixer::close(g_voice);
    g_voice = -1;
}
void music(double t) {
    if (!cfgInt("ny.sound", 1) || g_mode == OFF) { stopMusic(); return; }
    if (g_voice >= 0) return;
    const u32 have = __atomic_load_n(&g_frames, __ATOMIC_ACQUIRE);
    if (!have) return;
    const double drop = g_hit ? (double)g_hit / RATE : (double)g_pack.drop;
    // Отсчёт выйдет из динамика на задержку карты позже: берём дорожку с опережением.
    const double at = t + drop + (double)((int)hda::latencyMs() + cfgInt("ny.soundMs", 0)) / 1000.0;
    if (at < 0) return;
    const u32 frame = (u32)(at * RATE);
    if (frame + RATE / 10 >= have) return;
    g_voice = audio::mixer::openSample("Новый год", g_pcm + (u64)frame * 2, have - frame, RATE, 2, audio::mixer::CAT_MUSIC);
    klog::f("новый год: музыка с %u мс, до полуночи %d мс\n", (u32)(at * 1000), (int)(-t * 1000));
}

// --- рисование -----------------------------------------------------------

void runPar(void (*job)(int, void*), void* ctx, int pieces) {
    struct Pass { void (*job)(int, void*); void* ctx; } pass{ job, ctx };
    ui::par::run([](int i, int, void* c) { Pass* p = (Pass*)c; p->job(i, p->ctx); }, &pass, pieces);
}

struct Level { int div, quality; };
constexpr Level LEVELS[] = { { 1, 2 }, { 1, 1 }, { 2, 2 }, { 2, 1 }, { 2, 0 }, { 3, 0 }, { 4, 0 } };
constexpr int NLEVELS = (int)(sizeof LEVELS / sizeof LEVELS[0]);

// Представление на одну поверхность: своё внутреннее разрешение и растяжка до экрана.
class Stage {
public:
    ~Stage() { release(); if (show_) freeBytes(show_); }
    void release() { if (mem_) freeBytes(mem_); if (small_.px) small_.release(); mem_ = nullptr; w_ = h_ = 0; }

    bool setup(int w, int h, int role, int level) {
        if (!show_) { void* m = allocBytes(sizeof(Show)); if (!m) return false; show_ = new (m) Show(); }
        release();
        level_ = level; div_ = LEVELS[level].div;
        const int sw = (w + div_ - 1) / div_ + (div_ > 1), sh = (h + div_ - 1) / div_ + (div_ > 1);
        mem_ = allocBytes(Show::needed(sw, sh));
        if (!mem_ || (div_ > 1 && !small_.alloc(sw, sh))) { release(); return false; }
        w_ = w; h_ = h; role_ = role;
        return show_->begin(&g_pack, sw, sh, mem_, role, LEVELS[level].quality);
    }
    // Счёт легче салюта. Меряем оба заранее, самый тяжёлый миг каждого, и берём для них свои уровни.
    void fit(int w, int h, int role, int budgetMs, double t) {
        Surface probe;
        for (int& l : phase_) l = NLEVELS - 1;
        if (probe.alloc(w, h)) {
            phase_[0] = measure(probe, role, budgetMs, 0, -31);
            phase_[1] = measure(probe, role, budgetMs, phase_[0], .25);
            probe.release();
        }
        setup(w, h, role, phase_[t >= 0]);
        klog::f("новый год: экран %dx%d, уровень %d, для салюта %d\n", w, h, phase_[0], phase_[1]);
    }
    // Полночь: уровень меняется под вспышкой, этого не видно.
    void follow(double t) {
        const int want = phase_[t >= 0];
        if (mem_ && want != level_) setup(w_, h_, role_, want);
    }
    void draw(Surface& s, double t) {
        if (!mem_ || s.w < w_ || s.h < h_) return;
        if (div_ == 1) { show_->frame(Target{ s.px, w_, h_, s.stride }, t, runPar); return; }
        show_->frame(Target{ small_.px, small_.w, small_.h, small_.stride }, t, runPar);
        out_ = &s;
        runPar(stretchJob, this, h_ / 32 + 1);
    }
    bool ready() const { return mem_ != nullptr; }
    int level() const { return level_; }
    bool fits(int w, int h) const { return w == w_ && h == h_; }
private:
    int measure(Surface& probe, int role, int budgetMs, int level, double at) {
        for (; level < NLEVELS - 1; ++level) {
            if (!setup(probe.w, probe.h, role, level)) continue;
            constexpr int FRAMES = 5;
            draw(probe, at - .02);
            const u64 from = wm::nowMs();
            for (int i = 0; i < FRAMES; ++i) draw(probe, at + i * .05);
            const u32 ms = (u32)(wm::nowMs() - from) / FRAMES;
            klog::f("новый год: уровень %d, %s: кадр %u мс из %d\n", level, at < 0 ? "счёт" : "салют", ms, budgetMs);
            if (ms <= (u32)budgetMs) break;
        }
        return level;
    }
    static void stretchJob(int piece, void* self) { ((Stage*)self)->stretch(piece * 32, imin((piece + 1) * 32, ((Stage*)self)->h_)); }
    void stretch(int y0, int y1) {
        const u32 M = 0xFF00FF, d = (u32)div_;
        for (int y = y0; y < y1; ++y) {
            const u32 fy = (u32)y % d * 256 / d;
            const u32 *a = small_.row(y / div_), *b = small_.row(imin(y / div_ + 1, small_.h - 1));
            u32* o = out_->row(y);
            for (int x = 0; x < w_; ++a, ++b) {
                // Столбец из двух строк, дальше между столбцами.
                const u32 l = mix(a[0], b[0], fy, M), r = mix(a[1], b[1], fy, M);
                for (u32 k = 0; k < d && x < w_; ++k, ++x) o[x] = mix(l, r, k * 256 / d, M) | 0xFF000000;
            }
        }
    }
    static u32 mix(u32 a, u32 b, u32 k, u32 M) {
        const u32 rb = ((a & M) * (256 - k) + (b & M) * k) >> 8 & M, g = ((a >> 8 & 255) * (256 - k) + (b >> 8 & 255) * k) & 0xFF00;
        return rb | g;
    }
    Show* show_ = nullptr;
    void* mem_ = nullptr;
    Surface small_;
    Surface* out_ = nullptr;
    int w_ = 0, h_ = 0, div_ = 1, level_ = 0, role_ = 0;
    int phase_[2] = {};                                     // уровни: счёт, салют
};

// --- экран ---------------------------------------------------------------

class Screen;
Screen* g_screen[MAX_SCREENS];
int g_screens = 0;
void stopShow(bool byHand);

class Screen : public Window {
public:
    Screen(Rect area, int role, int budget)
        : Window("Новый год", area.w, area.h, WF_POPUP | WF_TOPMOST | WF_ABOVEALL | WF_NOTASKBAR | WF_NOSHADOW), role_(role), budget_(budget) {
        frame = area;
        radius = 0; solidBg = true; fadeMs = 0;
        setTimer(FRAME_MS);
    }
    ~Screen() override { for (int i = 0; i < g_screens; ++i) if (g_screen[i] == this) g_screen[i] = nullptr; }
    void onTimer() override { invalidate(); }
    bool onKey(const KeyEvent& e) override { if (e.down && e.key == keyboard::K_ESC) stopShow(true); return true; }
    void onMouse(const MouseEvent& e) override {
        if (e.type == MOUSE_DOWN && e.clicks >= 2) stopShow(true);
    }
    Color background() const override { return rgb(0x000000); }
    void paint(Painter& p) override {
        Surface& s = p.surface();
        if (!stage_.ready() || !stage_.fits(s.w, s.h)) stage_.fit(s.w, s.h, role_, budget_, nowT());
        const double t = nowT();
        if (g_mode == REAL && last_ < REFIT && t >= REFIT) stage_.fit(s.w, s.h, role_, budget_, t);
        stage_.follow(t);
        last_ = t;
        const u64 from = wm::nowMs();
        stage_.draw(s, t);
        const u64 took = wm::nowMs() - from;
        sum_ += took; if (took > worst_) worst_ = took;
        if (++count_ == 300) {
            klog::f("новый год: экран %d, до полуночи %d с, кадр %u мс, худший %u мс, %d кадров/с\n", role_, (int)-t, (u32)(sum_ / 300), (u32)worst_, (int)(300000 / imax(1, (int)(wm::nowMs() - since_))));
            sum_ = worst_ = 0; count_ = 0; since_ = wm::nowMs();
        }
    }
private:
    Stage stage_;
    int role_, budget_, count_ = 0;
    u64 sum_ = 0, worst_ = 0, since_ = wm::nowMs();
    double last_ = 0;
};

void startShow(Mode mode, double from) {
    if (!g_packOk) return;
    stopShow(false);
    prepareMusic();
    wm::closeTransients();
    g_mode = mode; g_frozen = false;
    const double ms = (double)wm::nowMs() / 1000.0;
    g_base = mode == TEST ? from - ms : ms;
    const int outs = fb::outputCount(), first = fb::primaryOutput();
    int n = 0;
    for (int i = 0; i < outs; ++i) if (fb::output(i) && fb::output(i)->config.width > 0) ++n;
    const int budget = imax(12, 32 / imax(1, n));
    int role = 1;
    for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i < imax(1, outs) && g_screens < MAX_SCREENS; ++i) {
            // Основной экран добавляется последним: клавиатура будет у него.
            if ((i == first || outs <= 1) != (pass == 1)) continue;
            const auto* o = fb::output(i);
            const Rect area = o ? Rect(o->config.x, o->config.y, o->config.width, o->config.height) : Rect(0, 0, wm::screenW(), wm::screenH());
            if (area.w <= 0) continue;
            Screen* w = new Screen(area, pass ? 0 : role, budget);
            if (!pass) role = !role;
            g_screen[g_screens++] = w;
            wm::add(w, pass == 1);
        }
    wm::setCursorHidden(true);
    klog::f("новый год: показ, экранов %d, до полуночи %d с\n", g_screens, (int)-nowT());
}

void stopShow(bool byHand) {
    if (byHand && g_mode == REAL) {
        g_dismissed = true;
        setCfgInt("ny.armed", 0);
    }
    g_mode = OFF;
    stopMusic();
    for (int i = 0; i < g_screens; ++i) if (g_screen[i]) g_screen[i]->destroy();
    g_screens = 0;
    wm::setCursorHidden(false);
}

bool waiting() { return cfgInt("ny.armed", 0) && !g_dismissed && clockT() < TAIL / 2; }

// --- окно с кнопкой ------------------------------------------------------

constexpr int W0 = 900, H0 = 590, PREV_W = 520, PREV_H = 292, PAD = 24;

class NewYearWin : public Form {
public:
    Button *bWait, *bEnd, *bMinute, *bAll;
    Switch* sound;
    Slider* shift;
    NewYearWin() : Form("Новый год", W0, H0, WF_DECOR | WF_NOMAX) {
        copyIcon();
        bWait = add(new Button("", BTN_PRIMARY, "alarm-clock"));
        bEnd = add(new Button("Финал, 12 секунд", BTN_SECONDARY, "play"));
        bMinute = add(new Button("Последняя минута", BTN_SECONDARY, "play"));
        bAll = add(new Button("Всё ускоренно, 2 минуты", BTN_SECONDARY, "play"));
        sound = add(new Switch(cfgInt("ny.sound", 1) != 0));
        shift = add(new Slider(-300, 300, cfgInt("ny.soundMs", 0)));
        bWait->onClick = [this] {
            if (clockT() >= TAIL / 2) { startShow(TEST, 0); return; }
            const bool on = !waiting();
            setCfgInt("ny.armed", on);
            g_dismissed = false;
            if (on) { prepareMusic(); net::ntp::syncNow(); }
            refresh();
        };
        bEnd->onClick = [] { startShow(TEST, -12); };
        bMinute->onClick = [] { startShow(TEST, -60); };
        bAll->onClick = [] { startShow(FAST, 0); };
        sound->onChange = [this] { setCfgInt("ny.sound", sound->on); };
        shift->onChange = [this] { setCfgInt("ny.soundMs", shift->value); invalidate(); };
        prepareMusic();
        layout();
        refresh();
        setTimer(40);
    }
    ~NewYearWin() override;
    void copyIcon();
    void refresh() { bWait->setText(waiting() ? "Не ждать" : clockT() < -LEAD ? "Ждать 23:40 и начать" : "Начать сейчас"); bWait->kind = waiting() ? BTN_SECONDARY : BTN_PRIMARY; invalidate(); }
    void layout() override {
        const int x = PAD + PREV_W + PAD, w = clientW() - x - PAD;
        bWait->setRect(Rect(x, PAD + PREV_H - 52, w, 52));
        const int y = PAD + PREV_H + 62, bw = (clientW() - PAD * 2 - 24) / 3;
        bEnd->setRect(Rect(PAD, y, bw, 42)); bMinute->setRect(Rect(PAD + bw + 12, y, bw, 42)); bAll->setRect(Rect(PAD + (bw + 12) * 2, y, bw, 42));
        sound->setRect(Rect(PAD, y + 76, 48, 28));
        shift->setRect(Rect(clientW() - PAD - 300, y + 72, 300, 34));
    }
    void onTimer() override {
        Form::onTimer();
        if (g_screens) return;                              // под показом окно не видно
        if (preview_.ready() || !failed_) invalidate(Rect(PAD, PAD, PREV_W, PREV_H));
        const int s = (int)(-clockT());
        if (s != shown_) { shown_ = s; refresh(); }
    }
    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fill(Rect(0, 0, clientW(), clientH()), t.window);
        const Rect pr(PAD, PAD, PREV_W, PREV_H);
        if (p.visible(pr)) paintPreview(p, pr);
        const int x = PAD + PREV_W + PAD, w = clientW() - x - PAD;
        const double left = -clockT();
        p.textIn(Rect(x, PAD, w, 26), "До Нового года по Москве", F.body, t.textDim, AL_LEFT | AL_VCENTER);
        char big[32] = "С праздником!";
        if (left > 0) { const int s = newyear::secondsLeft(left); const int v[3] = { s / 3600, s / 60 % 60, s % 60 }; int k = 0; for (int i = 0; i < 3; ++i) { if (i) big[k++] = ':'; if (v[i] >= 100) big[k++] = (char)('0' + v[i] / 100 % 10); big[k++] = (char)('0' + v[i] / 10 % 10); big[k++] = (char)('0' + v[i] % 10); } big[k] = 0; }
        p.textIn(Rect(x, PAD + 28, w, 60), big, font(left > 0 ? 48 : 32, 800), t.text, AL_LEFT | AL_VCENTER);
        const net::ntp::State st = net::ntp::state();
        p.textWrap(Rect(x, PAD + 100, w, 48), st.synced ? "Часы сверены по сети." : "Часы не сверены: нет интернета. Полночь может уйти на секунды.", F.small, st.synced ? t.textDim : t.danger, 20);
        p.textWrap(Rect(x, PAD + 162, w, 70), waiting() ? "Жду. В 23:40 отсчёт сам откроется на всех экранах, даже после перезагрузки. Компьютер не выключайте." : "Нажмите, и в 23:40 отсчёт сам откроется на всех экранах.", F.small, t.text, 20);
        const int y = PAD + PREV_H;
        p.textIn(Rect(PAD, y + 26, 500, 28), "Проверить заранее", F.sub, t.text, AL_LEFT | AL_VCENTER);
        p.textIn(Rect(PAD + 62, y + 138, 260, 28), "Музыка на этом компьютере", F.body, t.text, AL_LEFT | AL_VCENTER);
        const int v = cfgInt("ny.soundMs", 0);
        char ms[48]; { int k = 0; const char* a = "Звук раньше на "; while (*a) ms[k++] = *a++; int q = v; if (q < 0) { ms[k++] = '-'; q = -q; } if (q >= 100) ms[k++] = (char)('0' + q / 100); if (q >= 10) ms[k++] = (char)('0' + q / 10 % 10); ms[k++] = (char)('0' + q % 10); for (const char* b = " мс"; *b;) ms[k++] = *b++; ms[k] = 0; }
        p.textIn(Rect(clientW() - PAD - 300 - 230, y + 138, 214, 28), ms, F.body, t.text, AL_RIGHT | AL_VCENTER);
        p.textWrap(Rect(PAD, y + 190, clientW() - PAD * 2, 60), "Выйти из показа: Esc или двойной щелчок. Пока отсчёт ждёт и идёт, экран не гаснет и не блокируется.", F.small, t.textDim, 20);
    }
private:
    void paintPreview(Painter& p, Rect r) {
        const int k = p.pixelScale();
        if (!pic_.px && !failed_) failed_ = !pic_.alloc(r.w * k, r.h * k) || !preview_.setup(r.w * k, r.h * k, 0, k > 1 ? 2 : 0);
        if (failed_) return;
        pic_.scale = k;
        // Крутим последние секунды и начало праздника.
        const u64 at = wm::nowMs() % 30000;
        preview_.draw(pic_, (double)at / 1000.0 - 8);
        p.blitScaledRound(pic_, r, 12);
        p.strokeRound(r, 12, theme().borderPx, theme().ink);
    }
    Stage preview_;
    Surface pic_;
    bool failed_ = false;
    int shown_ = -1;
};
NewYearWin* g_win = nullptr;
NewYearWin::~NewYearWin() { pic_.release(); g_win = nullptr; }
void NewYearWin::copyIcon() { int i = 0; for (const char* s = "app-newyear"; *s && i < (int)sizeof(icon) - 1; ++s) icon[i++] = *s; icon[i] = 0; }
}

bool newyearBusy() {
    if (g_mode != OFF) return true;
    if (!cfgInt("ny.armed", 0) || g_dismissed) return false;
    const double t = clockT();
    // Ждущий компьютер не должен уснуть и запереться за вечер: отсчёт открылся бы под замком.
    return t > -12 * 3600.0 && t < TAIL / 2;
}

bool newyearScreen() { return g_mode != OFF; }

void newyearTick() {
    if (g_mode != OFF) {
        const double t = nowT();
        music(t);
        wm::setCursorHidden(true);
        if (t > TAIL) stopShow(true);
        if (g_mode != REAL && waiting() && clockT() >= -LEAD) startShow(REAL, 0);      // проба затянулась
        return;
    }
    static u64 next = 0;
    if (wm::nowMs() < next) return;
    next = wm::nowMs() + 100;
    if (!g_packOk && !(g_packOk = g_pack.open(yvak_newyear_start, (u32)(yvak_newyear_end - yvak_newyear_start)))) { next = ~0ull; klog::f("новый год: данные не читаются\n"); return; }
    if (!cfgInt("ny.armed", 0) || g_dismissed) return;
    const double t = clockT();
    // Свежая сверка часов: по разу за два часа, за полчаса и за две минуты до начала.
    static int asked = 0;
    const int stage = t > -LEAD - 120 ? 3 : t > -LEAD - 1800 ? 2 : t > -LEAD - 7200 ? 1 : 0;
    if (stage > asked) { asked = stage; net::ntp::syncNow(); prepareMusic(); }
    // Сразу после включения ядра заняты загрузкой, и замер скорости выбрал бы картинку похуже.
    if (wm::nowMs() < SETTLE_MS && t < FREEZE) return;
    if (t >= -LEAD && t < TAIL / 2) startShow(REAL, 0);
}

Window* launchNewYear(const char* arg) {
    if (!g_packOk) g_packOk = g_pack.open(yvak_newyear_start, (u32)(yvak_newyear_end - yvak_newyear_start));
    if (arg && !strcmp(arg, "final")) { startShow(TEST, -12); return nullptr; }
    if (arg && !strcmp(arg, "minute")) { startShow(TEST, -60); return nullptr; }
    if (arg && !strcmp(arg, "fast")) { startShow(FAST, 0); return nullptr; }
    if (g_win) { g_win->minimized = false; g_win->requestFocus(); return g_win; }
    g_win = new NewYearWin();
    g_win->centerOn(nullptr);
    wm::add(g_win, true);
    return g_win;
}
}
