// ЫвакОС - субтитры SRT, WebVTT и ASS/SSA: время, чистый текст без разметки, поиск реплик
// на текущий момент. Ядра тут нет, проверяет tests/test_video.cpp.
#pragma once
#include "../types.h"

namespace yvak::media::subs {
struct Cue { u32 from, to; int at, len; };   // миллисекунды и кусок общего текста

namespace detail {
struct Line { const char* s; int n; };
inline bool digit(char c) { return c >= '0' && c <= '9'; }
inline bool starts(Line l, const char* w) { int i = 0; for (; w[i]; ++i) if (i >= l.n || l.s[i] != w[i]) return false; return true; }

// [ч:]мм:сс[.,]доли. Возвращает, сколько знаков съедено, 0 - не время.
inline int stamp(const char* s, int n, u32& ms) {
    int i = 0, parts = 0;
    u32 total = 0;
    for (;;) {
        int d = 0; u32 v = 0;
        while (i < n && digit(s[i]) && d < 4) { v = v * 10 + (u32)(s[i++] - '0'); ++d; }
        if (!d) return 0;
        total = total * 60 + v;
        ++parts;
        if (i < n && s[i] == ':' && parts < 3) { ++i; continue; }
        break;
    }
    if (parts < 2) return 0;
    ms = total * 1000;
    if (i < n && (s[i] == '.' || s[i] == ',')) {
        ++i;
        u32 unit = 100;
        while (i < n && digit(s[i])) { ms += (u32)(s[i++] - '0') * unit; unit /= 10; }
    }
    return i;
}
inline int skipSpace(Line l, int i) { while (i < l.n && (l.s[i] == ' ' || l.s[i] == '\t')) ++i; return i; }
}

// text - файл в UTF-8, out - место под чистый текст, не меньше n байт. Возвращает число реплик,
// по возрастанию начала.
class Parser {
public:
    Parser(const char* text, int n, char* out, Cue* cues, int max) : s_(text), n_(n), out_(out), cues_(cues), max_(max) {}

    int run() {
        using namespace detail;
        if (n_ >= 3 && (u8)s_[0] == 0xEF && (u8)s_[1] == 0xBB && (u8)s_[2] == 0xBF) p_ = 3;
        Line l;
        while (count_ < max_ && next(l)) {
            if (starts(l, "Dialogue:")) { dialogue(l); continue; }
            u32 a, b;
            if (!range(l, a, b)) continue;
            begin(a, b);
            // Текст идёт до пустой строки.
            while (next(l) && l.n) { if (used_ > cues_[count_].at) out_[used_++] = '\n'; clean(l.s, l.n, false); }
            end();
        }
        sort();
        return count_;
    }

private:
    const char* s_;
    int n_;
    char* out_;
    Cue* cues_;
    int max_, p_ = 0, used_ = 0, count_ = 0;

    bool next(detail::Line& l) {
        if (p_ >= n_) return false;
        int a = p_;
        while (p_ < n_ && s_[p_] != '\n') ++p_;
        int e = p_++;
        while (e > a && (s_[e - 1] == '\r' || s_[e - 1] == ' ' || s_[e - 1] == '\t')) --e;
        l = { s_ + a, e - a };
        return true;
    }
    static bool range(detail::Line l, u32& a, u32& b) {
        int i = detail::skipSpace(l, 0), k = detail::stamp(l.s + i, l.n - i, a);
        if (!k) return false;
        i = detail::skipSpace(l, i + k);
        if (i + 3 > l.n || l.s[i] != '-' || l.s[i + 1] != '-' || l.s[i + 2] != '>') return false;
        i = detail::skipSpace(l, i + 3);
        return detail::stamp(l.s + i, l.n - i, b) != 0;
    }
    // Dialogue: слой,начало,конец,стиль,имя,поля x3,эффект,текст
    void dialogue(detail::Line l) {
        int comma = 0, i = 9;
        u32 a = 0, b = 0;
        bool ok = true;
        for (; i < l.n && comma < 9; ++i) {
            if (l.s[i] != ',') continue;
            ++comma;
            int from = detail::skipSpace(l, i + 1);
            if (comma == 1) ok = ok && detail::stamp(l.s + from, l.n - from, a);
            if (comma == 2) ok = ok && detail::stamp(l.s + from, l.n - from, b);
        }
        if (comma < 9 || !ok) return;
        begin(a, b);
        clean(l.s + i, l.n - i, true);
        end();
    }
    void begin(u32 a, u32 b) { cues_[count_] = { a, b, used_, 0 }; }
    void end() {
        Cue& c = cues_[count_];
        while (used_ > c.at && (out_[used_ - 1] == '\n' || out_[used_ - 1] == ' ')) --used_;
        c.len = used_ - c.at;
        if (c.len && c.to > c.from) ++count_; else used_ = c.at;
    }
    // Разметку <i>, {\an8} выкидываем. Одинокая < остаётся текстом.
    void clean(const char* s, int n, bool ass) {
        for (int i = 0; i < n; ++i) {
            char c = s[i], close = c == '<' ? '>' : c == '{' && (ass || (i + 1 < n && s[i + 1] == '\\')) ? '}' : 0;
            if (close) {
                bool tag = c == '{' || (i + 1 < n && (s[i + 1] == '/' || (s[i + 1] | 32) >= 'a'));
                int e = i;
                while (tag && e < n && s[e] != close) ++e;
                if (tag && e < n) { i = e; continue; }
            }
            if (c == '\\' && ass && i + 1 < n && (s[i + 1] == 'N' || s[i + 1] == 'n' || s[i + 1] == 'h')) { out_[used_++] = s[++i] == 'h' ? ' ' : '\n'; continue; }
            if (c == '&' && !ass) { int k = entity(s + i, n - i); if (k) { i += k - 1; continue; } }
            out_[used_++] = c;
        }
    }
    int entity(const char* s, int n) {
        static const struct { const char* name; char ch; } E[] = { { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&nbsp;", ' ' }, { "&quot;", '"' } };
        for (const auto& e : E) {
            if (!detail::starts({ s, n }, e.name)) continue;
            out_[used_++] = e.ch;
            int k = 0;
            while (e.name[k]) ++k;
            return k;
        }
        return 0;
    }
    // Почти всегда уже по порядку, у ASS бывают перестановки: вставками дёшево.
    void sort() {
        for (int i = 1; i < count_; ++i) {
            Cue c = cues_[i];
            int k = i;
            for (; k > 0 && cues_[k - 1].from > c.from; --k) cues_[k] = cues_[k - 1];
            cues_[k] = c;
        }
    }
};

// Реплики, которые видно в момент ms: до max номеров в which. Начала идут по возрастанию,
// поэтому назад смотрим недалеко: реплика дольше BACK соседей не живёт.
inline int active(const Cue* c, int n, u32 ms, int* which, int max) {
    constexpr int BACK = 16;
    int lo = 0, hi = n;
    while (lo < hi) { int m = (lo + hi) / 2; if (c[m].from <= ms) lo = m + 1; else hi = m; }
    int k = 0;
    for (int i = lo > BACK ? lo - BACK : 0; i < lo && k < max; ++i) if (ms < c[i].to) which[k++] = i;
    return k;
}

// Подходит ли файл субтитров к фильму: "кино.srt", "кино.ru.srt" к "кино.mp4".
inline bool matches(const char* movie, const char* sub) {
    int dot = -1, n = 0;
    for (; movie[n]; ++n) if (movie[n] == '.') dot = n;
    if (dot < 0) dot = n;
    for (int i = 0; i < dot; ++i) if (sub[i] != movie[i]) return false;
    const char* e = sub + dot;
    if (*e != '.') return false;
    const char* last = e;
    for (const char* p = e; *p; ++p) if (*p == '.') last = p;
    static const char* const EXT[] = { ".srt", ".vtt", ".ass", ".ssa" };
    for (const char* x : EXT) {
        int i = 0;
        while (x[i] && (last[i] | 32) == (x[i] | 32)) ++i;
        if (!x[i] && !last[i]) return true;
    }
    return false;
}
}
