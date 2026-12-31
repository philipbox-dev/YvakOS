// ЫвакОС - достать из JSON отдельные значения, ничего не строя в памяти. Для коротких
// ответов серверов. Битый текст даёт пустое значение, за край не выходит.
#pragma once
#include "../types.h"

namespace yvak {
class JsonPeek {
public:
    JsonPeek() = default;
    JsonPeek(const char* s, const char* e) : p_(s), e_(e) { space(p_); }
    bool ok() const { return p_ && p_ < e_; }

    JsonPeek operator[](const char* key) const {
        if (!ok() || *p_ != '{') return {};
        const char* q = p_ + 1;
        for (;;) {
            space(q);
            if (q >= e_ || *q != '"') return {};
            const char* k = q + 1;
            skip(q, 0);
            int i = 0;
            while (key[i] && k + i < e_ && k[i] == key[i]) ++i;
            bool hit = !key[i] && k + i < e_ && k[i] == '"';
            space(q);
            if (q >= e_ || *q != ':') return {};
            ++q;
            if (hit) return JsonPeek(q, e_);
            if (!skip(q, 0)) return {};
            space(q);
            if (q >= e_ || *q != ',') return {};
            ++q;
        }
    }
    JsonPeek operator[](int n) const {
        if (!ok() || *p_ != '[') return {};
        const char* q = p_ + 1;
        for (;; --n) {
            space(q);
            if (q >= e_ || *q == ']') return {};
            if (!n) return JsonPeek(q, e_);
            if (!skip(q, 0)) return {};
            space(q);
            if (q >= e_ || *q != ',') return {};
            ++q;
        }
    }
    double num(double def = 0) const {
        if (!ok()) return def;
        const char* q = p_;
        bool minus = *q == '-', any = false;
        if (minus) ++q;
        double v = 0, unit = 0.1;
        for (; q < e_ && *q >= '0' && *q <= '9'; ++q) { v = v * 10 + (*q - '0'); any = true; }
        if (q < e_ && *q == '.') for (++q; q < e_ && *q >= '0' && *q <= '9'; ++q, unit /= 10) v += (*q - '0') * unit;
        return !any ? def : minus ? -v : v;
    }
    int round(int def = 0) const { double v = num((double)def); return (int)(v < 0 ? v - 0.5 : v + 0.5); }
    // Строка в UTF-8. Не влезло - обрезается по целой букве. false - это не строка.
    bool str(char* out, int cap) const {
        int k = 0;
        if (cap > 0) out[0] = 0;
        if (!ok() || *p_ != '"') return false;
        for (const char* q = p_ + 1; q < e_ && *q != '"';) {
            char b[4]; int n = 0;
            if (*q != '\\') { do b[n++] = *q++; while (n < 4 && q < e_ && ((u8)*q & 0xC0) == 0x80); }
            else if (++q < e_) {
                char c = *q++;
                if (c == 'u') n = unicode(q, b);
                else b[n++] = c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' || c == 'b' || c == 'f' ? ' ' : c;
            }
            if (k + n >= cap) break;
            for (int i = 0; i < n; ++i) out[k++] = b[i];
        }
        out[k] = 0;
        return true;
    }

private:
    const char* p_ = nullptr;
    const char* e_ = nullptr;
    static constexpr int DEEP = 32;

    void space(const char*& q) const { while (q < e_ && (*q == ' ' || *q == '\n' || *q == '\r' || *q == '\t')) ++q; }
    bool skip(const char*& q, int depth) const {
        space(q);
        if (q >= e_ || depth > DEEP) return false;
        if (*q == '"') {
            for (++q; q < e_ && *q != '"'; ++q) if (*q == '\\') ++q;
            if (q >= e_) { q = e_; return false; }
            ++q;
            return true;
        }
        if (*q == '{' || *q == '[') {
            char close = *q == '{' ? '}' : ']';
            ++q;
            for (;;) {
                space(q);
                if (q >= e_) return false;
                if (*q == close) { ++q; return true; }
                if (*q == ',' || *q == ':') { ++q; continue; }
                if (!skip(q, depth + 1)) return false;
            }
        }
        const char* from = q;
        while (q < e_ && *q != ',' && *q != '}' && *q != ']' && *q != ' ' && *q != '\n' && *q != '\r' && *q != '\t' && *q != ':') ++q;
        return q > from;
    }
    int hex(const char*& q) const {
        int v = 0;
        for (int i = 0; i < 4 && q < e_; ++i, ++q) {
            char c = *q;
            int d = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
            if (d < 0) return '?';
            v = v * 16 + d;
        }
        return v;
    }
    int unicode(const char*& q, char* b) const {
        u32 c = (u32)hex(q);
        if (c >= 0xD800 && c < 0xDC00 && q + 1 < e_ && q[0] == '\\' && q[1] == 'u') {
            q += 2;
            u32 lo = (u32)hex(q);
            c = lo >= 0xDC00 && lo < 0xE000 ? 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00) : '?';
        }
        if (c >= 0xD800 && c < 0xE000) c = '?';
        if (c < 32) c = ' ';
        if (c < 0x80) { b[0] = (char)c; return 1; }
        if (c < 0x800) { b[0] = (char)(0xC0 | c >> 6); b[1] = (char)(0x80 | (c & 63)); return 2; }
        if (c < 0x10000) { b[0] = (char)(0xE0 | c >> 12); b[1] = (char)(0x80 | (c >> 6 & 63)); b[2] = (char)(0x80 | (c & 63)); return 3; }
        b[0] = (char)(0xF0 | c >> 18); b[1] = (char)(0x80 | (c >> 12 & 63)); b[2] = (char)(0x80 | (c >> 6 & 63)); b[3] = (char)(0x80 | (c & 63));
        return 4;
    }
};
}
