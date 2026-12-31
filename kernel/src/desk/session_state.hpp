// ЫвакОС - запись открытых окон, чтобы после перезагрузки стол выглядел как раньше.
// Текст: строка окна "@программа<TAB>стол<TAB>x,y,ш,в<TAB>флаги<TAB>текущая вкладка", под ней
// по строке на открытый файл, папку или адрес. Разбор проверяет tests/test_session.cpp.
#pragma once
#include "../types.h"

namespace yvak::desk::sess {
enum Flag { S_MAX = 1, S_MIN = 2, S_ACTIVE = 4 };
struct Win {
    char app[32] = "";
    int desk = 0, x = 0, y = 0, w = 0, h = 0, flags = 0, current = 0;
};

class Writer {
public:
    Writer(char* buf, int cap) : b_(buf), cap_(cap) { if (cap_ > 0) b_[0] = 0; }
    // Окно пишется целиком или никак: обрезанная строка вернула бы не тот файл.
    void begin(const Win& w) {
        mark_ = n_; full_ = false;
        ch('@'); str(w.app);
        const int v[] = { w.desk, w.x, w.y, w.w, w.h, w.flags, w.current };
        for (int i = 0; i < 7; ++i) { ch('\t'); num(v[i]); }
        ch('\n');
    }
    void item(const char* s) {
        if (!*s) return;
        for (const char* p = s; *p; ++p) if (*p == '\n' || *p == '\r') return;
        str(s); ch('\n');
    }
    void end() { if (full_) n_ = mark_; if (cap_ > 0) b_[n_] = 0; }
    int length() const { return n_; }

private:
    char* b_;
    int cap_, n_ = 0, mark_ = 0;
    bool full_ = false;
    void ch(char c) { if (n_ < cap_ - 1) b_[n_++] = c; else full_ = true; }
    void str(const char* s) { while (*s) ch(*s++); }
    void num(int v) {
        if (v < 0) { ch('-'); v = -v; }
        char t[12]; int k = 0;
        do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (k) ch(t[--k]);
    }
};

class Reader {
public:
    Reader(const char* s, int n) : p_(s), e_(s + n) {}
    bool window(Win& w) {
        while (p_ < e_ && *p_ != '@') skipLine();
        if (p_ >= e_) return false;
        ++p_;
        w = Win();
        int k = 0;
        while (p_ < e_ && *p_ != '\t' && *p_ != '\n') { if (k < (int)sizeof(w.app) - 1) w.app[k++] = *p_; ++p_; }
        w.app[k] = 0;
        int* v[] = { &w.desk, &w.x, &w.y, &w.w, &w.h, &w.flags, &w.current };
        for (int* to : v) if (p_ < e_ && *p_ == '\t') { ++p_; *to = num(); }
        skipLine();
        return true;
    }
    // Следующая строка этого окна. Длиннее cap - пропускается.
    bool item(char* out, int cap) {
        while (p_ < e_ && *p_ != '@') {
            const char* s = p_;
            while (p_ < e_ && *p_ != '\n') ++p_;
            int n = (int)(p_ - s);
            if (p_ < e_) ++p_;
            if (!n || n >= cap) continue;
            for (int i = 0; i < n; ++i) out[i] = s[i];
            out[n] = 0;
            return true;
        }
        return false;
    }

private:
    const char *p_, *e_;
    void skipLine() { while (p_ < e_ && *p_ != '\n') ++p_; if (p_ < e_) ++p_; }
    int num() {
        bool neg = p_ < e_ && *p_ == '-';
        if (neg) ++p_;
        int v = 0;
        while (p_ < e_ && *p_ >= '0' && *p_ <= '9') { if (v < 100000000) v = v * 10 + (*p_ - '0'); ++p_; }
        return neg ? -v : v;
    }
};
}
