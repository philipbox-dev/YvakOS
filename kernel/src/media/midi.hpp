// ЫвакОС - MIDI: разбор Standard MIDI File (форматы 0 и 1) и свой синтезатор
// General MIDI на простых генераторах: без банка сэмплов, зато весь в нескольких
// сотнях строк. Семейства инструментов GM звучат по-разному (форма волны, огибающая,
// фильтр), 10-й канал - ударные из шума и синусов. Выход 48 кГц стерео, 16 бит.
// Проверяет test_midi на хосте.
#pragma once
#include "../types.h"

namespace yvak::media::midi {
constexpr u32 RATE = 48000;
constexpr int VOICES = 32;
constexpr int MAX_EVENTS = 200000;

struct Event {
    u32 tick;
    u8 status, d1, d2;
    u8 track;
    u32 tempo;          // для мета-события темпа (status 0xFF), иначе 0
};

// ---------- Разбор файла ----------
class Song {
public:
    Event* ev = nullptr;
    int n = 0;
    u16 division = 480;
    u64 totalSamples = 0;   // длина с хвостом затухания

    ~Song() { delete[] ev; }

    // data живёт только на время parse: события копируются к себе.
    bool parse(const u8* d, u32 len) {
        if (len < 14 || !eq4(d, "MThd")) return false;
        u32 hl = be32(d + 4);
        if (hl < 6 || 8 + hl > len) return false;
        u16 fmt = be16(d + 8), ntr = be16(d + 10);
        division = be16(d + 12);
        if (fmt > 1 || !ntr || (division & 0x8000) || !division) return false;   // SMPTE не берём
        ev = new Event[MAX_EVENTS];
        if (!ev) return false;
        u32 p = 8 + hl;
        for (u16 t = 0; t < ntr && p + 8 <= len; ++t) {
            if (!eq4(d + p, "MTrk")) { p += 8 + be32(d + p + 4); continue; }
            u32 tl = be32(d + p + 4), s = p + 8, e = s + tl;
            if (e > len) e = len;
            readTrack(d, s, e, (u8)t);
            p = s + tl;
        }
        sortByTick();
        totalSamples = samplesAt(lastTick()) + RATE * 2;
        return n > 0;
    }

    // Время в отсчётах для тика с учётом всех смен темпа до него.
    u64 samplesAt(u32 tick) const {
        u64 us = 0; u32 tempo = 500000, at = 0;
        for (int i = 0; i < n && ev[i].tick <= tick; ++i) {
            if (ev[i].status != 0xFF) continue;
            us += (u64)(ev[i].tick - at) * tempo / division;
            at = ev[i].tick; tempo = ev[i].tempo;
        }
        us += (u64)(tick - at) * tempo / division;
        return us * RATE / 1000000;
    }

    u32 lastTick() const { return n ? ev[n - 1].tick : 0; }

private:
    static bool eq4(const u8* p, const char* s) { return p[0] == s[0] && p[1] == s[1] && p[2] == s[2] && p[3] == s[3]; }
    static u32 be32(const u8* p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
    static u16 be16(const u8* p) { return (u16)((p[0] << 8) | p[1]); }

    static bool vlq(const u8* d, u32& p, u32 e, u32& out) {
        out = 0;
        for (int k = 0; k < 4; ++k) {
            if (p >= e) return false;
            u8 b = d[p++];
            out = (out << 7) | (b & 0x7F);
            if (!(b & 0x80)) return true;
        }
        return false;
    }

    void push(u32 tick, u8 st, u8 a, u8 b, u8 tr, u32 tempo = 0) {
        if (n >= MAX_EVENTS) return;
        ev[n++] = Event{ tick, st, a, b, tr, tempo };
    }

    void readTrack(const u8* d, u32 p, u32 e, u8 tr) {
        u32 tick = 0; u8 run = 0;
        while (p < e) {
            u32 dt;
            if (!vlq(d, p, e, dt)) return;
            tick += dt;
            if (p >= e) return;
            u8 st = d[p];
            if (st == 0xFF) {                         // мета
                if (p + 2 > e) return;
                u8 type = d[p + 1];
                p += 2;
                u32 ml;
                if (!vlq(d, p, e, ml) || p + ml > e) return;
                if (type == 0x51 && ml == 3) push(tick, 0xFF, 0, 0, tr, ((u32)d[p] << 16) | ((u32)d[p + 1] << 8) | d[p + 2]);
                if (type == 0x2F) return;
                p += ml;
                continue;
            }
            if (st == 0xF0 || st == 0xF7) {           // SysEx пропускаем
                ++p;
                u32 sl;
                if (!vlq(d, p, e, sl) || p + sl > e) return;
                p += sl;
                continue;
            }
            if (st & 0x80) { run = st; ++p; }
            else if (!run) return;                    // данные без статуса: файл битый
            u8 hi = run & 0xF0;
            int need = (hi == 0xC0 || hi == 0xD0) ? 1 : 2;
            if (p + (u32)need > e) return;
            u8 a = d[p], b = need == 2 ? d[p + 1] : 0;
            p += (u32)need;
            push(tick, run, a & 0x7F, b & 0x7F, tr);
        }
    }

    // Устойчивая сортировка слиянием по тику: порядок внутри тика сохраняется.
    void sortByTick() {
        Event* tmp = new Event[n > 0 ? n : 1];
        if (!tmp) return;
        for (int w = 1; w < n; w *= 2) {
            for (int lo = 0; lo < n; lo += 2 * w) {
                int mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n;
                int a = lo, b = mid, k = lo;
                while (a < mid && b < hi) tmp[k++] = ev[b].tick < ev[a].tick ? ev[b++] : ev[a++];
                while (a < mid) tmp[k++] = ev[a++];
                while (b < hi) tmp[k++] = ev[b++];
            }
            for (int i = 0; i < n; ++i) ev[i] = tmp[i];
        }
        delete[] tmp;
    }
};

// ---------- Синтезатор ----------
enum Wave : u8 { W_SINE, W_TRI, W_SAW, W_SQUARE, W_PULSE, W_NOISE, W_ORGAN, W_PIANO };

struct Patch {
    Wave wave;
    u16 attackMs, decayMs;
    u8 sustain;         // 0..255
    u16 releaseMs;
    u8 cutoff;          // одна полюсная фильтрация: 255 - без неё, меньше - мягче
};

// По патчу на семейство GM (8 программ на семейство).
constexpr Patch FAMILY[16] = {
    { W_PIANO, 2, 1600, 0, 300, 200 },    // фортепиано
    { W_SINE, 1, 700, 0, 400, 255 },      // перкуссия с высотой: колокольчики
    { W_ORGAN, 8, 50, 230, 80, 255 },     // орган
    { W_SAW, 2, 900, 30, 250, 110 },      // гитара
    { W_TRI, 4, 600, 140, 120, 160 },     // бас
    { W_SAW, 90, 200, 210, 350, 120 },    // струнные
    { W_SAW, 120, 300, 200, 500, 100 },   // ансамбль
    { W_SAW, 30, 200, 200, 150, 150 },    // медные
    { W_SQUARE, 25, 200, 190, 120, 120 }, // язычковые
    { W_TRI, 40, 150, 210, 180, 200 },    // флейты
    { W_SQUARE, 5, 300, 200, 150, 200 },  // синтез, ведущие
    { W_SAW, 300, 500, 200, 900, 90 },    // синтез, подклад
    { W_PULSE, 30, 600, 140, 400, 140 },  // синтез, эффекты
    { W_SAW, 5, 800, 60, 300, 150 },      // этнические
    { W_SINE, 1, 250, 0, 150, 255 },      // ударные с высотой
    { W_NOISE, 50, 400, 120, 400, 120 },  // звуковые эффекты
};

class Synth {
public:
    Synth() { reset(); }

    void reset() {
        for (auto& v : v_) v = Voice{};
        for (int c = 0; c < 16; ++c) ch_[c] = Chan{};
        noise_ = 0x12345678u;
    }

    void event(const Event& e) {
        u8 hi = e.status & 0xF0, c = e.status & 0x0F;
        Chan& ch = ch_[c];
        switch (hi) {
            case 0x90: if (e.d2) { noteOn(c, e.d1, e.d2); break; } [[fallthrough]];
            case 0x80: noteOff(c, e.d1); break;
            case 0xB0:
                if (e.d1 == 7) ch.volume = e.d2;
                else if (e.d1 == 10) ch.pan = e.d2;
                else if (e.d1 == 11) ch.expr = e.d2;
                else if (e.d1 == 64) { ch.sustain = e.d2 >= 64; if (!ch.sustain) releaseHeld(c); }
                else if (e.d1 == 120 || e.d1 == 123) { for (auto& v : v_) if (v.on && v.ch == c) { v.stage = e.d1 == 120 ? 4 : 3; v.held = false; } }
                else if (e.d1 == 121) { ch.volume = 100; ch.expr = 127; ch.pan = 64; ch.bend = 8192; ch.sustain = false; }
                break;
            case 0xC0: ch.program = e.d1; break;
            case 0xE0: ch.bend = (u16)(e.d1 | (e.d2 << 7)); retune(c); break;
            default: break;
        }
    }

    // Стерео, чередование L R.
    void render(i16* out, u32 frames) {
        for (u32 i = 0; i < frames; ++i) {
            i32 l = 0, r = 0;
            for (auto& v : v_) {
                if (!v.on) continue;
                i32 s = sample(v);
                l += (i32)((i64)s * v.gl >> 8);
                r += (i32)((i64)s * v.gr >> 8);
            }
            // Сумма голосов: мягкий потолок, чтобы аккорды не рвались.
            out[i * 2] = clip(l >> 1);
            out[i * 2 + 1] = clip(r >> 1);
        }
    }

    int active() const { int k = 0; for (auto& v : v_) k += v.on; return k; }

private:
    struct Chan {
        u8 program = 0, volume = 100, expr = 127, pan = 64;
        u16 bend = 8192;
        bool sustain = false;
    };
    struct Voice {
        bool on = false, held = false, drum = false;
        u8 ch = 0, note = 0, vel = 0, stage = 0;    // 0 атака, 1 спад, 2 удержание, 3 отпускание, 4 тишина
        u32 phase = 0, inc = 0, phase2 = 0, inc2 = 0;
        i32 env = 0;                                // 0..(1<<24)
        i32 aStep = 0, dStep = 0, rStep = 0, sLevel = 0;
        i32 lp = 0; u8 cutoff = 255;
        Wave wave = W_SINE;
        i32 gl = 0, gr = 0;
        u32 age = 0;
        i32 sweep = 0;                               // для бочки: падение высоты
    };

    static i16 clip(i32 v) { return (i16)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

    // Синус четверть-волной через многочлен: без таблиц и плавающей точки.
    static i32 sine(u32 ph) {
        i32 x = (i32)(ph >> 16);                     // 0..65535 за период
        bool neg = x >= 32768;
        if (neg) x -= 32768;
        // Парабола Бхаскары на половине периода: 4x(32768-x)/32768^2, точность около 0.1%
        i64 y = (i64)4 * x * (32768 - x);            // до 2^32
        i32 s = (i32)(y >> 15);                      // 0..32768
        // Уточнение: s*(0.775 + 0.225*s)
        s = (i32)(((i64)s * (25395 + ((i64)7373 * s >> 15))) >> 15);
        return neg ? -s : s;
    }

    u32 rnd() { noise_ ^= noise_ << 13; noise_ ^= noise_ >> 17; noise_ ^= noise_ << 5; return noise_; }

    // Шаг фазы (2^32 на период) для ноты с поправкой в центах. Ля первой октавы (69) -
    // 440 Гц, от неё полутоны по таблице 2^(k/12) в Q16 и сдвиг на октавы.
    static u32 noteInc(int note, int bendCents) {
        static const u32 SEMI[13] = { 65536, 69433, 73562, 77936, 82570, 87480, 92682, 98193,
                                      104032, 110218, 116772, 123715, 131072 };
        constexpr u64 A4 = 39370534;                 // 440 * 2^32 / 48000
        i32 cents = (note - 69) * 100 + bendCents;
        i32 semis = cents >= 0 ? cents / 100 : -((-cents + 99) / 100);
        i32 frac = cents - semis * 100;              // 0..99
        i32 oct = semis >= 0 ? semis / 12 : -((-semis + 11) / 12);
        i32 st = semis - oct * 12;                   // 0..11
        u64 ratio = ((u64)SEMI[st] * (u64)(100 - frac) + (u64)SEMI[st + 1] * (u64)frac) / 100;
        u64 inc = A4 * ratio >> 16;
        if (oct > 0) inc <<= oct; else if (oct < 0) inc >>= -oct;
        return (u32)(inc > 0x7FFFFFFF ? 0x7FFFFFFF : inc);
    }

    static i32 msSteps(u16 ms, i32 span) { u32 n = (u32)ms * (RATE / 1000); return n ? span / (i32)n + 1 : span; }

    void gains(Voice& v) {
        const Chan& c = ch_[v.ch];
        i32 g = (i32)v.vel * c.volume * c.expr / (127 * 127 / 2);   // до 254
        i32 pan = v.drum ? 64 : c.pan;
        v.gl = g * (127 - pan) / 64;
        v.gr = g * (pan + 1) / 64;
        if (v.gl > 512) v.gl = 512;
        if (v.gr > 512) v.gr = 512;
    }

    Voice& freeVoice() {
        Voice* best = &v_[0];
        for (auto& v : v_) if (!v.on) return v;
        for (auto& v : v_) if (v.stage >= 3 && v.age > best->age) best = &v;
        if (best->stage >= 3) return *best;
        for (auto& v : v_) if (v.age > best->age) best = &v;
        return *best;
    }

    void noteOn(u8 c, u8 note, u8 vel) {
        // Та же нота ещё звучит: глушим старую, как настоящий инструмент.
        for (auto& v : v_) if (v.on && v.ch == c && v.note == note && v.stage < 3) v.stage = 3;
        Voice& v = freeVoice();
        v = Voice{};
        v.on = true; v.ch = c; v.note = note; v.vel = vel;
        v.drum = c == 9;
        const i32 FULL = 1 << 24;
        if (v.drum) setupDrum(v, note);
        else {
            const Patch& p = FAMILY[(ch_[c].program >> 3) & 15];
            v.wave = p.wave; v.cutoff = p.cutoff;
            v.aStep = msSteps(p.attackMs, FULL);
            v.sLevel = (i32)p.sustain << 16;
            v.dStep = msSteps(p.decayMs, FULL - v.sLevel > 0 ? FULL - v.sLevel : 1);
            v.rStep = msSteps(p.releaseMs, FULL);
            v.inc = noteInc(note, bendCents(c));
            v.inc2 = v.inc * 2;
            // Высокие ноты фортепиано и гитары гаснут быстрее.
            if (p.wave == W_PIANO || p.wave == W_SAW) v.dStep += v.dStep * (note > 60 ? note - 60 : 0) / 24;
        }
        gains(v);
    }

    void setupDrum(Voice& v, u8 note) {
        const i32 FULL = 1 << 24;
        v.aStep = FULL;
        v.sLevel = 0;
        if (note == 35 || note == 36) {              // бочка: синус с падающей высотой
            v.wave = W_SINE; v.inc = noteInc(40, 0); v.sweep = (i32)(v.inc / 600);
            v.dStep = msSteps(350, FULL); v.cutoff = 255;
        } else if (note == 38 || note == 40 || note == 37 || note == 39) {   // малый, хлопок
            v.wave = W_NOISE; v.inc = noteInc(62, 0);
            v.dStep = msSteps(note == 39 ? 180 : 220, FULL); v.cutoff = 200;
        } else if (note == 42 || note == 44 || note == 46) {   // хэт
            v.wave = W_NOISE; v.dStep = msSteps(note == 46 ? 400 : 70, FULL); v.cutoff = 255;
        } else if (note == 49 || note == 51 || note == 52 || note == 55 || note == 57 || note == 59) {   // тарелки
            v.wave = W_NOISE; v.dStep = msSteps(1400, FULL); v.cutoff = 255;
        } else if (note >= 41 && note <= 50) {       // томы
            v.wave = W_SINE; v.inc = noteInc(note + 5, 0); v.sweep = (i32)(v.inc / 3000);
            v.dStep = msSteps(400, FULL); v.cutoff = 255;
        } else {                                     // прочее: короткий тон с шумом
            v.wave = W_TRI; v.inc = noteInc(note + 12, 0);
            v.dStep = msSteps(200, FULL); v.cutoff = 220;
        }
        v.rStep = msSteps(80, FULL);
    }

    i32 bendCents(u8 c) const { return ((i32)ch_[c].bend - 8192) * 200 / 8192; }

    void retune(u8 c) {
        for (auto& v : v_) if (v.on && v.ch == c && !v.drum) { v.inc = noteInc(v.note, bendCents(c)); v.inc2 = v.inc * 2; }
    }

    void noteOff(u8 c, u8 note) {
        for (auto& v : v_) {
            if (!v.on || v.ch != c || v.note != note || v.stage >= 3) continue;
            if (ch_[c].sustain) v.held = true;
            else if (!v.drum) v.stage = 3;
        }
    }

    void releaseHeld(u8 c) { for (auto& v : v_) if (v.on && v.ch == c && v.held) { v.held = false; v.stage = 3; } }

    i32 osc(Voice& v) {
        u32 ph = v.phase;
        v.phase += v.inc;
        switch (v.wave) {
            case W_SINE: return sine(ph);
            case W_TRI: { i32 x = (i32)(ph >> 16); return x < 32768 ? x * 2 - 32768 : 98303 - x * 2; }
            case W_SAW: return (i32)(ph >> 16) - 32768;
            case W_SQUARE: return ph < 0x80000000u ? 20000 : -20000;
            case W_PULSE: return ph < 0x40000000u ? 20000 : -12000;
            case W_NOISE: return (i32)(rnd() >> 17) - 16384;
            case W_ORGAN: { u32 p2 = ph * 2, p3 = ph * 3; return (sine(ph) * 2 + sine(p2) + sine(p3)) / 4; }
            case W_PIANO: { u32 p2 = ph * 2; return (sine(ph) * 3 + sine(p2)) / 4 + ((i32)(ph >> 16) - 32768) / 8; }
        }
        return 0;
    }

    i32 sample(Voice& v) {
        const i32 FULL = 1 << 24;
        switch (v.stage) {
            case 0: v.env += v.aStep; if (v.env >= FULL) { v.env = FULL; v.stage = 1; } break;
            case 1: v.env -= v.dStep; if (v.env <= v.sLevel) { v.env = v.sLevel; v.stage = 2; } break;
            case 2: break;
            case 3: v.env -= v.rStep; break;
            default: v.env = 0; break;
        }
        if (v.stage == 2 && v.sLevel == 0) v.env = 0;
        if (v.env <= 0) { v.on = false; return 0; }
        ++v.age;
        if (v.sweep && v.inc > (u32)v.sweep * 40) v.inc -= (u32)v.sweep / 4;
        i32 s = osc(v);
        if (v.cutoff < 255) { v.lp += (s - v.lp) * v.cutoff >> 8; s = v.lp; }
        return (i32)((i64)s * (v.env >> 9) >> 15);
    }

    Voice v_[VOICES];
    Chan ch_[16];
    u32 noise_;
};

// ---------- Проигрыватель: песня + синтезатор + время ----------
class Player {
public:
    Song song;

    bool open(const u8* d, u32 len) { if (!song.parse(d, len)) return false; restart(); return true; }

    u64 total() const { return song.totalSamples; }
    u64 pos() const { return sample_; }

    // Кадры стерео. Возвращает 0 в конце.
    u32 render(i16* out, u32 frames) {
        u32 done = 0;
        while (done < frames && sample_ < song.totalSamples) {
            // Все события, время которых наступило.
            while (next_ < song.n && nextAt_ <= sample_) { fire(); }
            u64 until = next_ < song.n ? nextAt_ : song.totalSamples;
            u32 n = frames - done;
            if (until - sample_ < n) n = (u32)(until - sample_);
            if (!n) continue;
            synth_.render(out + done * 2, n);
            sample_ += n; done += n;
        }
        return done;
    }

    // Перемотка: события до точки проигрываются без звука, чтобы сохранить программы и громкость.
    void seek(u64 target) {
        restart();
        while (next_ < song.n && nextAt_ <= target) {
            const Event& e = song.ev[next_];
            if ((e.status & 0xF0) != 0x90) fire(); else advance();
        }
        sample_ = target;
    }

private:
    void restart() {
        synth_.reset();
        next_ = 0; sample_ = 0; tempo_ = 500000; tickAt_ = 0; usAt_ = 0;
        computeNext();
    }
    void computeNext() {
        if (next_ >= song.n) return;
        u32 t = song.ev[next_].tick;
        u64 us = usAt_ + (u64)(t - tickAt_) * tempo_ / song.division;
        nextAt_ = us * RATE / 1000000;
    }
    void advance() {
        const Event& e = song.ev[next_];
        usAt_ += (u64)(e.tick - tickAt_) * tempo_ / song.division;
        tickAt_ = e.tick;
        if (e.status == 0xFF) tempo_ = e.tempo ? e.tempo : 500000;
        ++next_;
        computeNext();
    }
    void fire() {
        const Event& e = song.ev[next_];
        if (e.status != 0xFF) synth_.event(e);
        advance();
    }

    Synth synth_;
    int next_ = 0;
    u64 nextAt_ = 0, sample_ = 0, usAt_ = 0;
    u32 tempo_ = 500000, tickAt_ = 0;
};
}
