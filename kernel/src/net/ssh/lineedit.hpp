// ЫвакОС - строка ввода для удалённого терминала: правка, история, UTF-8. Рисует себя сама
// последовательностями xterm, одной строкой экрана: длинная едет вбок.
#pragma once
#include "bytes.hpp"

namespace yvak::net::ssh {
class LineEdit {
public:
    enum Event { NONE, LINE, CANCEL, END, TAB };  // CANCEL - Ctrl+C, END - Ctrl+D на пустой строке
    static constexpr int MAX = 500, HIST = 32;

    Buf out;                                      // что отправить терминалу
    int cols = 80;

    void prompt(const char* p) { scopy(prompt_, p, sizeof(prompt_)); n_ = at_ = 0; hist_ = 0; esc_ = 0; draw(); }
    // Один байт с той стороны. LINE - строка готова, text() её отдаёт.
    Event key(u8 c) {
        if (esc_) { escape(c); return NONE; }
        if (more_) {
            if ((c & 0xC0) != 0x80) { more_ = 0; return key(c); }
            cp_ = cp_ << 6 | (c & 0x3F);
            if (!--more_) insert(cp_);
            return NONE;
        }
        bool cr = cr_;
        cr_ = false;
        switch (c) {
            case '\n': if (cr) return NONE; [[fallthrough]];
            case '\r': cr_ = c == '\r'; at_ = n_; draw(); out.text("\r\n"); remember(); return LINE;
            case 3: out.text("^C\r\n"); n_ = at_ = 0; return CANCEL;
            case 4: if (!n_) { out.text("\r\n"); return END; } erase(at_); return NONE;
            case 8: case 127: if (at_) erase(--at_); return NONE;
            case 9: return TAB;
            case 1: at_ = 0; break;
            case 5: at_ = n_; break;
            case 2: if (at_) --at_; break;
            case 6: if (at_ < n_) ++at_; break;
            case 11: n_ = at_; break;
            case 12: out.text("\x1b[H\x1b[2J"); break;
            case 14: history(-1); return NONE;
            case 16: history(1); return NONE;
            case 21: cut(0); break;
            case 23: { int a = at_; while (a && t_[a - 1] == ' ') --a; while (a && t_[a - 1] != ' ') --a; cut(a); break; }
            case 27: esc_ = 1; arg_ = 0; return NONE;
            default:
                if (c < 32) return NONE;
                if (c < 0x80) { insert(c); return NONE; }
                more_ = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
                cp_ = c & (0x3Fu >> more_);
                return NONE;
        }
        draw();
        return NONE;
    }
    // Строка до курсора или целиком, UTF-8.
    void text(char* o, int cap, bool toCursor = false) const {
        int k = 0;
        for (int i = 0; i < (toCursor ? at_ : n_) && k + 4 < cap; ++i) k += utf8(t_[i], o + k);
        o[k] = 0;
    }
    void insertText(const char* s) {              // дополнение по Tab
        for (; *s;) { u32 c = (u8)*s++; int m = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0; if (m) c &= 0x3Fu >> m; while (m-- && *s) c = c << 6 | ((u8)*s++ & 0x3F); insert(c, false); }
        draw();
    }
    void draw() {
        int p = 0;
        for (const char* c = prompt_; *c; ++c) p += ((u8)*c & 0xC0) != 0x80;
        int room = cols - p - 1;
        if (room < 10) room = 10;
        int from = at_ > room ? at_ - room : 0, to = n_ - from > room ? from + room : n_;
        out.text("\r"); out.text("\x1b[1m"); out.text(prompt_); out.text("\x1b[0m");
        for (int i = from; i < to; ++i) { char u[4]; out.put(u, (u64)utf8(t_[i], u)); }
        out.text("\x1b[K");
        if (to > at_) { char m[16] = "\x1b["; scatNum(m, (u64)(to - at_), sizeof(m)); scat(m, "D", sizeof(m)); out.text(m); }
    }

private:
    char prompt_[200] = {};
    u32 t_[MAX] = {}, cp_ = 0;
    int n_ = 0, at_ = 0, esc_ = 0, arg_ = 0, more_ = 0;
    bool cr_ = false;
    char past_[HIST][MAX * 2] = {};
    int nPast_ = 0, hist_ = 0;                    // hist_ - на сколько строк ушли назад

    static int utf8(u32 c, char* o) {
        if (c < 0x80) { o[0] = (char)c; return 1; }
        if (c < 0x800) { o[0] = (char)(0xC0 | c >> 6); o[1] = (char)(0x80 | (c & 63)); return 2; }
        if (c < 0x10000) { o[0] = (char)(0xE0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
        o[0] = (char)(0xF0 | (c >> 18 & 7)); o[1] = (char)(0x80 | (c >> 12 & 63)); o[2] = (char)(0x80 | (c >> 6 & 63)); o[3] = (char)(0x80 | (c & 63));
        return 4;
    }
    void insert(u32 c, bool show = true) {
        if (n_ >= MAX || c < 32 || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000) || (c >= 0x7F && c < 0xA0)) return;
        for (int i = n_; i > at_; --i) t_[i] = t_[i - 1];
        t_[at_++] = c; ++n_;
        if (show) draw();
    }
    void erase(int i) { if (i >= n_) return; for (; i + 1 < n_; ++i) t_[i] = t_[i + 1]; --n_; draw(); }
    void cut(int from) { int d = at_ - from; for (int i = at_; i < n_; ++i) t_[i - d] = t_[i]; n_ -= d; at_ = from; }
    void escape(u8 c) {
        if (esc_ == 1) { esc_ = c == '[' || c == 'O' ? 2 : 0; return; }
        if (c >= '0' && c <= '9') { arg_ = arg_ * 10 % 1000 + c - '0'; return; }
        if (c == ';') { arg_ = 0; return; }
        esc_ = 0;
        if (c == 'A') history(1); else if (c == 'B') history(-1);
        else if (c == 'C') { if (at_ < n_) ++at_; draw(); }
        else if (c == 'D') { if (at_) --at_; draw(); }
        else if (c == 'H' || (c == '~' && (arg_ == 1 || arg_ == 7))) { at_ = 0; draw(); }
        else if (c == 'F' || (c == '~' && (arg_ == 4 || arg_ == 8))) { at_ = n_; draw(); }
        else if (c == '~' && arg_ == 3) erase(at_);
    }
    void remember() {
        if (!n_ || t_[0] == ' ') return;          // с пробела в начале не запоминаем, как в bash
        char s[MAX * 2];
        text(s, sizeof(s));
        const char* last = nPast_ ? past_[(nPast_ - 1) % HIST] : "";
        if (len(last) == len(s) && !__builtin_memcmp(last, s, len(s))) return;
        scopy(past_[nPast_++ % HIST], s, MAX * 2);
    }
    void history(int d) {
        int max = nPast_ < HIST ? nPast_ : HIST, h = hist_ + d;
        if (h < 0 || h > max) return;
        hist_ = h;
        n_ = at_ = 0;
        if (h) insertText(past_[(nPast_ - h) % HIST]); else draw();
    }
};
}
