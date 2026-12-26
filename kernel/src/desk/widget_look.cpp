// ЫвакОС - оформление отдельного виджета (см. widget_look.hpp).
#include "widget_look.hpp"

namespace yvak::desk {
using namespace yvak::ui;
namespace {
struct Out {
    char* b; int cap, n = 0;
    void c(char ch) { if (n < cap - 1) b[n++] = ch; b[n < cap ? n : cap - 1] = 0; }
    void s(const char* t) { while (*t) c(*t++); }
    void num(int v) {
        if (v < 0) { c('-'); v = -v; }
        char d[12]; int k = 0;
        do { d[k++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (k) c(d[--k]);
    }
    void hex(Color col) {
        static const char H[] = "0123456789abcdef";
        c('#');
        for (int sh = 20; sh >= 0; sh -= 4) c(H[(col >> sh) & 0xF]);
    }
};

int hexv(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

int toInt(const char* s, int len) {
    int v = 0, sign = 1, i = 0;
    if (i < len && s[i] == '-') { sign = -1; ++i; }
    for (; i < len && s[i] >= '0' && s[i] <= '9'; ++i) v = v * 10 + (s[i] - '0');
    return v * sign;
}

bool keyIs(const char* k, int kl, const char* name) {
    int i = 0;
    for (; i < kl && name[i]; ++i) if (k[i] != name[i]) return false;
    return i == kl && !name[i];
}

void writePart(Out& o, const LookPart& p, const char* pre) {
    auto key = [&](const char* k) { o.s(pre); o.s(k); o.c('='); };
    if (p.text) { key("text"); o.hex(p.text); o.c(';'); }
    if (p.bg) { key("bg"); o.hex(p.bg); o.c(';'); }
    if (p.accent) { key("accent"); o.hex(p.accent); o.c(';'); }
    if (p.opacity >= 0) { key("op"); o.num(p.opacity); o.c(';'); }
    if (p.frame >= 0) { key("frame"); o.num(p.frame); o.c(';'); }
    if (p.shadow >= 0) { key("shadow"); o.num(p.shadow); o.c(';'); }
}

int clampFlag(int v) { return v < 0 ? -1 : v > 0 ? 1 : 0; }

bool readPart(LookPart& p, const char* k, int kl, const char* v, int vl) {
    if (keyIs(k, kl, "text")) return parseColor(v, vl, p.text);
    if (keyIs(k, kl, "bg")) return parseColor(v, vl, p.bg);
    if (keyIs(k, kl, "accent")) return parseColor(v, vl, p.accent);
    int n = toInt(v, vl);
    if (keyIs(k, kl, "op")) { p.opacity = n < 0 ? -1 : n > 100 ? 100 : n; return true; }
    if (keyIs(k, kl, "frame")) { p.frame = clampFlag(n); return true; }
    if (keyIs(k, kl, "shadow")) { p.shadow = clampFlag(n); return true; }
    return false;
}

void readPair(WidgetLook& l, const char* k, int kl, const char* v, int vl) {
    if (kl > 2 && k[0] == 't' && k[1] == '.') { readPart(l.temp, k + 2, kl - 2, v, vl); return; }
    if (readPart(l.base, k, kl, v, vl)) return;
    int n = toInt(v, vl);
    if (keyIs(k, kl, "until")) l.until = n > 0 ? n : 0;
    else if (keyIs(k, kl, "sec")) l.seconds = clampFlag(n);
    else if (keyIs(k, kl, "date")) l.date = clampFlag(n);
    else if (keyIs(k, kl, "h12")) l.hours12 = clampFlag(n);
}
}

bool parseColor(const char* s, int len, Color& out) {
    if (len > 0 && s[0] == '#') { ++s; --len; }
    if (len != 6) return false;
    u32 v = 0;
    for (int i = 0; i < 6; ++i) { int h = hexv(s[i]); if (h < 0) return false; v = v << 4 | (u32)h; }
    out = 0xFF000000u | v;
    return true;
}

const char* presetName(int i) {
    static const char* const N[PRESET_COUNT] = { "Как в теме", "Новый год", "Контраст", "Стекло", "Без фона" };
    return i >= 0 && i < PRESET_COUNT ? N[i] : "";
}

LookPart presetPart(int i) {
    LookPart p;
    switch (i) {
        case PRESET_NEWYEAR: p.text = 0xFFFFF4E0; p.bg = 0xFF0E4D2F; p.accent = 0xFFE23B3B; p.opacity = 92; p.frame = 1; p.shadow = 1; break;
        case PRESET_CONTRAST: p.text = 0xFFFFFFFF; p.bg = 0xFF000000; p.accent = 0xFFFFD400; p.opacity = 100; p.frame = 1; p.shadow = 0; break;
        case PRESET_GLASS: p.opacity = 45; p.frame = 0; p.shadow = 0; break;
        case PRESET_BARE: p.opacity = 0; p.frame = 0; p.shadow = 0; break;
        default: break;
    }
    return p;
}

const LookPart& activePart(const WidgetLook& l, int today) {
    return l.until && today <= l.until && l.temp.any() ? l.temp : l.base;
}

void applyLook(Theme& t, const LookPart& p) {
    Color bg = p.bg ? p.bg : t.card;
    if (p.text) {
        t.text = p.text;
        t.ink = p.text;
        t.textDim = mix(p.text, bg, 90);
        t.textFaint = mix(p.text, bg, 150);
    }
    if (p.bg) { t.card = p.bg; t.window = p.bg; }
    if (p.accent) { t.accent = p.accent; t.accentHover = p.accent; t.accentSoft = withAlpha(p.accent, 60); }
    if (p.opacity >= 0) t.card = withAlpha(t.card, (u32)(p.opacity * 255 / 100));
}

int formatLook(const WidgetLook& l, char* out, int cap) {
    if (cap <= 0) return 0;
    out[0] = 0;
    Out o{ out, cap };
    writePart(o, l.base, "");
    if (l.until && l.temp.any()) { writePart(o, l.temp, "t."); o.s("until="); o.num(l.until); o.c(';'); }
    if (l.seconds >= 0) { o.s("sec="); o.num(l.seconds); o.c(';'); }
    if (l.date >= 0) { o.s("date="); o.num(l.date); o.c(';'); }
    if (l.hours12 >= 0) { o.s("h12="); o.num(l.hours12); o.c(';'); }
    return o.n;
}

void parseLook(const char* s, WidgetLook& l) {
    l = WidgetLook();
    if (!s) return;
    while (*s) {
        const char* k = s;
        while (*s && *s != '=' && *s != ';') ++s;
        int kl = (int)(s - k);
        if (*s != '=') { if (*s) ++s; continue; }
        const char* v = ++s;
        while (*s && *s != ';') ++s;
        readPair(l, k, kl, v, (int)(s - v));
        if (*s) ++s;
    }
    if (!l.until) l.temp = LookPart();
}

int daysInMonth(int y, int m) {
    static const int D[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m < 1 || m > 12) return 30;
    bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    return m == 2 && leap ? 29 : D[m - 1];
}

int addDays(int ymd, int days) {
    int y = ymd / 10000, m = ymd / 100 % 100, d = ymd % 100;
    for (d += days; d > daysInMonth(y, m);) {
        d -= daysInMonth(y, m);
        if (++m > 12) { m = 1; ++y; }
    }
    return y * 10000 + m * 100 + d;
}
}
