// ЫвакОС - вирус ЫВАК-667. Старый ЫВАК-666 (apps/virus.cpp) портит кадр мимо wm и вешает
// машину, после него только кнопка сброса.
// Этот снимает экран и портит снимок (rot.hpp) поверх живого стола. Окна, файлы и настройки
// он не трогает: имена файлов только читает. Esc в любой момент убирает его сразу.
#include "desk.hpp"
#include "fileutil.hpp"
#include "rot.hpp"
#include "../apps/skull.hpp"
#include "../audio/audio.hpp"
#include "../drivers/keyboard.hpp"
#include "../lib/mutex.hpp"
#include "../lib/new.hpp"
#include "../lib/string.h"
#include "../ui/locale.hpp"
#include "../ui/text.hpp"
#include "../ui/wm.hpp"

namespace yvak::desk {
namespace {
using namespace yvak::ui;
using ui::locale::tr;

struct Str {
    char* p; int cap, n = 0;
    Str(char* b, int c) : p(b), cap(c) { p[0] = 0; }
    Str& add(const char* s) { while (*s && n < cap - 1) p[n++] = *s++; p[n] = 0; return *this; }
};

constexpr int TICK_MS = 40;
// Начало фаз в мс: первые сбои, распад, стирание, зависание, темнота, череп, темнота, сборка.
constexpr u64 T_ROT = 5000, T_ERASE = 14000, T_HANG = 21000, T_DARK = 22400, T_SKULL = 24000;
constexpr u64 T_BLANK = 32000, T_HEAL = 34000, T_END = 38500;
constexpr int MAX_NAMES = 48, NAME_CAP = 96;

class Prank : public Window {
public:
    Prank() : Window("ЫВАК-667", wm::screenW(), wm::screenH(), WF_TOPMOST | WF_NOSHADOW | WF_NOTASKBAR | WF_TRANSPARENT) {
        radius = 0;
        t0_ = wm::nowMs();
    }
    ~Prank() override { delete rot_; }

    // false - не хватило памяти на снимок.
    bool begin() {
        if (!wm::screenshot(clean_) || !bad_.alloc(clean_.w, clean_.h)) return false;
        copyFrame();
        rot_ = new Rot(bad_.px, clean_.px, clean_.w, clean_.h, (u32)t0_);
        if (!rot_) return false;
        collectNames(homeDir(), 0);
        sound_.open("ЫВАК-667");
        setTimer(TICK_MS);
        return true;
    }

    Color background() const override { return rgba(0, 0); }
    bool onKey(const KeyEvent& e) override {
        if (e.down && e.key == keyboard::K_ESC) close();
        return true;
    }

    void onTimer() override {
        const u64 t = wm::nowMs() - t0_;
        // Сменился режим экрана: снимок уже не тот.
        if (t >= T_END || wm::screenW() != clean_.w || wm::screenH() != clean_.h) { sound_.close(); close(); return; }
        if (t < T_ROT) {
            // Редкие короткие сбои: стол ещё живой, картинка каждый раз ломается заново.
            if (t >= nextBurst_) {
                copyFrame();
                for (int i = 0; i < 6; ++i) rot_->step(10);
                burstEnd_ = t + 60 + (u64)rot_->below(90);
                nextBurst_ = burstEnd_ + 300 + (u64)rot_->below((int)(T_ROT - t) / 3 + 200);
            }
        } else if (t < T_ERASE) {
            if (!rotting_) { rotting_ = true; copyFrame(); }
            rot_->step((int)((t - T_ROT) * 70 / (T_ERASE - T_ROT)));
        } else if (t < T_HANG) rot_->step(70 + (int)((t - T_ERASE) * 30 / (T_HANG - T_ERASE)));
        else if (t >= T_HEAL) rot_->heal((int)((t - T_HEAL) * 256 / (T_END - T_HEAL - 500)));
        noise(t);
        invalidate();
    }

    void paint(Painter& p) override {
        const u64 t = wm::nowMs() - t0_;
        const Rect r(0, 0, clientW(), clientH());
        if (t < T_ROT) {
            if (t < burstEnd_) p.blit(bad_, 0, 0);
            return;
        }
        if (t < T_DARK || t >= T_HEAL) {
            p.blit(bad_, 0, 0);
            if (t >= T_ERASE && t < T_DARK) paintErase(p, t < T_HANG ? t : T_HANG);
            return;
        }
        p.fill(r, rgb(0x000000));
        if (t >= T_SKULL && t < T_BLANK) paintSkull(p, t - T_SKULL);
    }

private:
    Surface clean_, bad_;
    Rot* rot_ = nullptr;
    audio::Voice sound_;
    char names_[MAX_NAMES][NAME_CAP];
    int nnames_ = 0;
    u64 t0_ = 0, nextBurst_ = 900, burstEnd_ = 0;
    bool rotting_ = false;
    u32 phase_ = 0, slow_ = 0;
    i16 pcm_[2048 * 2];

    void copyFrame() {
        for (int y = 0; y < clean_.h; ++y) memcpy(bad_.row(y), clean_.row(y), (u64)clean_.w * 4);
    }

    // Имена из домашней папки, только то, что уже в памяти. Скрытые не показываем.
    void collectNames(fs::Node* dir, int depth) {
        MutexTry g(fs::treeLock());
        if (!g.ok || !dir) return;
        for (fs::Node* c = dir->firstChild; c && nnames_ < MAX_NAMES; c = c->nextSibling) {
            if (c->name[0] == '.') continue;
            Str(names_[nnames_++], NAME_CAP).add("~/").add(depth ? dir->name : "").add(depth ? "/" : "").add(c->name);
            if (c->isDir && !depth) collectNames(c, 1);
        }
    }

    void paintErase(Painter& p, u64 t) {
        const Rect a = wm::primaryArea();
        const Face* f = font(18, REGULAR, MONO);
        const int lineH = 24, rows = a.h / lineH - 2;
        const int shown = (int)((t - T_ERASE) / 110);
        const int first = shown > rows ? shown - rows : 0;
        for (int i = first; i < shown; ++i) {
            const int y = a.y + lineH + (i - first) * lineH;
            char s[NAME_CAP + 48];
            Str o(s, sizeof(s));
            if (nnames_ && i % 4 != 3) o.add(tr("стирание ")).add(names_[(i - i / 4) % nnames_]);
            else {
                u32 v = (u32)i * 2654435761u;
                for (int k = 0; k < 6; ++k) { hex(o, v); o.add(" "); v = v * 1664525u + 1013904223u; }
            }
            const int w = textWidth(f, s);
            p.fill(Rect(a.x + 18, y, w + 12, lineH), rgb(0x000000));
            p.text(a.x + 24, y + 2, s, f, i % 4 == 3 ? rgb(0x7A1010) : rgb(0xE8E0CC));
        }
    }

    static void hex(Str& o, u32 v) {
        char h[9];
        for (int i = 0; i < 8; ++i) h[i] = "0123456789abcdef"[v >> (28 - 4 * i) & 15];
        h[8] = 0;
        o.add(h);
    }

    // Череп проступает из шума, строки дёргаются, часть знаков меняется на 6 и 7.
    void paintSkull(Painter& p, u64 t) {
        const Rect a = wm::primaryArea();
        const int size = a.h * 3 / 4 / (SKULL_ROWS + 4);
        const Face* f = font(size, BOLD, MONO);
        const int cw = textWidth(f, "$"), left = a.x + (a.w - cw * 46) / 2, top = a.y + (a.h - size * (SKULL_ROWS + 4)) / 2;
        const int solid = t > 2500 ? 100 : (int)(t * 100 / 2500);
        const bool jolt = t > 2500 && rot_->below(12) == 0;
        for (int r = 0; r < SKULL_ROWS; ++r) {
            char s[64];
            int n = 0;
            for (; kSkull[r][n] && n < 63; ++n) {
                char c = kSkull[r][n];
                if (c != ' ' && rot_->below(100) >= solid) c = ' ';
                else if (c == '$' && rot_->below(14) == 0) c = rot_->below(2) ? '6' : '7';
                else if (c == ' ' && solid < 100 && rot_->below(100) < 12 - solid / 9) c = '#';
                s[n] = c;
            }
            s[n] = 0;
            const int dx = jolt ? rot_->below(cw * 8) - cw * 4 : rot_->below(9) == 0 ? rot_->below(cw * 2) - cw : 0;
            if (jolt) p.text(left + dx + cw / 2, top + r * size, s, f, rgb(0x103A66));
            p.text(left + dx, top + r * size, s, f, jolt ? rgb(0xFF2A2A) : rgb(0xB01414));
        }
        if (t < 4000) return;
        const char* line = tr("ТЫ САМ МЕНЯ ЗАПУСТИЛ");
        const Face* big = font(size * 3 / 2, BOLD, MONO);
        p.text(a.x + (a.w - textWidth(big, line)) / 2 + rot_->below(3) - 1, top + size * (SKULL_ROWS + 2), line, big, rgb(0xE8E0CC));
    }

    // Гул с треском, на зависании звук заедает. Только через микшер: пищалка PC оглушает.
    void noise(u64 t) {
        constexpr u32 AHEAD = audio::RATE / 10;
        const bool silent = t < 900 || (t >= T_DARK && t < T_SKULL) || t >= T_BLANK;
        const bool hang = t >= T_HANG && t < T_DARK, skull = t >= T_SKULL;
        const int level = t < T_ROT ? (t < burstEnd_ ? 2500 : 0) : t < T_HANG ? 1200 + (int)((t - T_ROT) / 6) : 4500;
        u32 n = sound_.space();
        if (n > AHEAD) n = AHEAD;
        const u32 queuedMax = TICK_MS * audio::RATE / 1000 * 3 / 2;
        if (n > queuedMax) n = queuedMax;
        if (n > 2048) n = 2048;
        for (u32 i = 0; i < n; ++i) {
            slow_ += 3;
            phase_ += hang ? 9000 * 150 / 100 : (skull ? 3300 : 4800) + (slow_ >> 6) % 700;
            const int saw = (int)(phase_ >> 4 & 0xFFFF) - 32768;
            const int tri = (saw < 0 ? -saw : saw) * 2 - 32768;
            int v = (hang ? (saw > 0 ? 12000 : -12000) : tri) * level / 32768;
            if (!hang && rot_->below(900) < 2) v += rot_->below(level * 2 + 1) - level;
            pcm_[i * 2] = pcm_[i * 2 + 1] = (i16)(silent ? 0 : v);
        }
        if (n) sound_.write(pcm_, n);
    }
};

Prank* g_prank = nullptr;
}

bool startPrank() {
    for (int i = 0; i < wm::count(); ++i) if (wm::at(i) == g_prank && !g_prank->dead) return false;
    Prank* w = new Prank();
    if (!w || !w->begin()) { delete w; return false; }
    g_prank = w;
    wm::add(w, true);
    return true;
}
}
