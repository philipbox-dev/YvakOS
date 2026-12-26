// ЫвакОС - свой виджет рабочего стола: файл .ywidget в ~/Виджеты. Его собирает Конструктор
// виджетов, а рисует рабочий стол. Здесь только формат и подстановки, без окон и диска:
// это проверяет tests/test_ywidget.cpp.
//
// Файл текстовый, как ini:
//   name=Мои часы
//   size=300x180
//   card=1
//   [text]
//   x=16
//   y=12
//   w=268
//   h=60
//   size=48
//   bold=1
//   align=center
//   text={время}
// Сначала ключи самого виджета, потом элементы, каждый со своего заголовка в скобках.
#pragma once
#include "../ui/locale.hpp"
#include "../types.h"

namespace yvak::desk::yw {
enum Type { T_TEXT, T_RECT, T_CIRCLE, T_IMAGE, T_BAR, T_RING, T_ICON, T_BUTTON, T_COUNT };
enum Source { S_NONE, S_CPU, S_MEM, S_DISK, S_VOLUME, S_SECOND, S_HOUR, S_DAY, S_YEAR, S_COUNT };
enum Align { A_LEFT, A_CENTER, A_RIGHT };

inline const char* typeKey(int t) {
    static const char* const k[T_COUNT] = { "text", "rect", "circle", "image", "bar", "ring", "icon", "button" };
    return t >= 0 && t < T_COUNT ? k[t] : "text";
}
inline const char* typeName(int t) {
    static const char* const n[T_COUNT] = { "Текст", "Прямоугольник", "Круг", "Картинка", "Полоска", "Кольцо", "Значок", "Кнопка" };
    return t >= 0 && t < T_COUNT ? n[t] : "Текст";
}
inline const char* sourceKey(int s) {
    static const char* const k[S_COUNT] = { "none", "cpu", "mem", "disk", "volume", "second", "hour", "day", "year" };
    return s >= 0 && s < S_COUNT ? k[s] : "none";
}
inline const char* sourceName(int s) {
    static const char* const n[S_COUNT] = { "Ничего", "Процессор", "Память", "Диск", "Громкость", "Минута идёт", "Час идёт", "День идёт", "Год идёт" };
    return s >= 0 && s < S_COUNT ? n[s] : "Ничего";
}
inline const char* alignKey(int a) { return a == A_CENTER ? "center" : a == A_RIGHT ? "right" : "left"; }

constexpr int TEXT_CAP = 96, ARG_CAP = 128, NAME_CAP = 64;
constexpr int MAX_ELEMS = 40;
constexpr int MIN_SIDE = 60, MAX_SIDE = 1200;

struct Elem {
    int type = T_TEXT;
    int x = 0, y = 0, w = 120, h = 40;
    u32 color = 0, bg = 0;          // 0 - цвет темы
    int size = 18, radius = 8, align = A_LEFT;
    bool bold = false;
    int source = S_NONE;
    char text[TEXT_CAP] = {};
    char arg[ARG_CAP] = {};         // картинка, значок или приложение кнопки
};

struct Doc {
    char name[NAME_CAP] = {};
    int w = 300, h = 180;
    bool card = true;               // рамка виджета по теме; без неё элементы прямо на обоях
    u32 bg = 0;
    int n = 0;
    Elem e[MAX_ELEMS];
};

// Значения для подстановок и полосок: собирает рабочий стол, в тесте задаются руками.
struct Values {
    int hour = 0, minute = 0, second = 0, day = 1, month = 1, year = 2026, weekday = 0;
    int cpu = 0, mem = 0, disk = 0, volume = 0;
    const char* user = "";
    const char* weekdayName = "";
    const char* monthName = "";
};

namespace detail {
inline bool same(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }
inline void copy(char* d, int cap, const char* s, int n) {
    int i = 0;
    for (; i < n && i < cap - 1 && s[i]; ++i) d[i] = s[i];
    d[i] = 0;
}
inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
inline bool num(const char* s, int& out) {
    int sign = 1, v = 0;
    if (*s == '-') { sign = -1; ++s; }
    if (!*s) return false;
    for (; *s; ++s) { if (*s < '0' || *s > '9') return false; v = v * 10 + (*s - '0'); if (v > 100000) return false; }
    out = v * sign;
    return true;
}
inline int hexd(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
// #RRGGBB или #RRGGBBAA в ARGB. Пустая строка и "theme" - цвет темы (0).
inline u32 color(const char* s) {
    if (*s != '#') return 0;
    ++s;
    int len = 0;
    while (s[len]) ++len;
    if (len != 6 && len != 8) return 0;
    u32 v = 0;
    for (int i = 0; i < len; ++i) { int d = hexd(s[i]); if (d < 0) return 0; v = v << 4 | (u32)d; }
    if (len == 6) return 0xFF000000u | v;
    return (v >> 8) | (v << 24);
}
inline int keyOf(const char* const* keys, int n, const char* v) {
    for (int i = 0; i < n; ++i) if (same(keys[i], v)) return i;
    return -1;
}

inline void docKey(Doc& d, const char* k, const char* v) {
    int n = 0;
    if (same(k, "name")) copy(d.name, NAME_CAP, v, NAME_CAP);
    else if (same(k, "size")) {
        int w = 0, h = 0, i = 0;
        while (v[i] >= '0' && v[i] <= '9') w = w * 10 + (v[i++] - '0');
        if (v[i] == 'x' || v[i] == 'X') { ++i; while (v[i] >= '0' && v[i] <= '9') h = h * 10 + (v[i++] - '0'); }
        if (w && h) { d.w = clampi(w, MIN_SIDE, MAX_SIDE); d.h = clampi(h, MIN_SIDE, MAX_SIDE); }
    }
    else if (same(k, "card") && num(v, n)) d.card = n != 0;
    else if (same(k, "bg")) d.bg = color(v);
}

inline void elemKey(Elem& e, const char* k, const char* v) {
    int n = 0;
    if (same(k, "text")) { copy(e.text, TEXT_CAP, v, TEXT_CAP); return; }
    if (same(k, "arg") || same(k, "path") || same(k, "icon") || same(k, "app")) { copy(e.arg, ARG_CAP, v, ARG_CAP); return; }
    if (same(k, "color")) { e.color = color(v); return; }
    if (same(k, "bg")) { e.bg = color(v); return; }
    if (same(k, "align")) { e.align = same(v, "center") ? A_CENTER : same(v, "right") ? A_RIGHT : A_LEFT; return; }
    if (same(k, "source")) {
        for (int s = 0; s < S_COUNT; ++s) if (same(v, sourceKey(s))) { e.source = s; return; }
        return;
    }
    if (!num(v, n)) return;
    if (same(k, "x")) e.x = clampi(n, -MAX_SIDE, MAX_SIDE);
    else if (same(k, "y")) e.y = clampi(n, -MAX_SIDE, MAX_SIDE);
    else if (same(k, "w")) e.w = clampi(n, 1, MAX_SIDE);
    else if (same(k, "h")) e.h = clampi(n, 1, MAX_SIDE);
    else if (same(k, "size")) e.size = clampi(n, 8, 160);
    else if (same(k, "radius")) e.radius = clampi(n, 0, 400);
    else if (same(k, "bold")) e.bold = n != 0;
}

struct Out {
    char* p; int cap, n;
    void put(const char* s) { while (*s && n < cap - 1) p[n++] = *s++; }
    void num(int v) {
        char b[12]; int k = 0;
        bool neg = v < 0;
        unsigned u = neg ? (unsigned)(-v) : (unsigned)v;
        do { b[k++] = (char)('0' + u % 10); u /= 10; } while (u);
        if (neg) put("-");
        while (k) { char c[2] = { b[--k], 0 }; put(c); }
    }
    void kv(const char* k, const char* v) { put(k); put("="); put(v); put("\n"); }
    void ki(const char* k, int v) { put(k); put("="); num(v); put("\n"); }
    void col(const char* k, u32 c) {
        if (!c) return;
        const char* hx = "0123456789ABCDEF";
        char b[10] = { '#' };
        u32 rgb = c & 0xFFFFFF, a = c >> 24;
        for (int i = 0; i < 6; ++i) b[1 + i] = hx[(rgb >> (20 - 4 * i)) & 15];
        int len = 7;
        if (a != 255) { b[7] = hx[a >> 4]; b[8] = hx[a & 15]; len = 9; }
        b[len] = 0;
        kv(k, b);
    }
};

inline void two(char* o, int& k, int v) { o[k++] = (char)('0' + v / 10 % 10); o[k++] = (char)('0' + v % 10); }
}

// Разобрать файл. Непонятные строки пропускаются, лишние элементы отбрасываются.
inline bool parse(const char* text, int len, Doc& d) {
    d = Doc();
    if (!text || len <= 0) return false;
    Elem* cur = nullptr;
    int i = 0;
    while (i < len) {
        int e = i;
        while (e < len && text[e] != '\n') ++e;
        int s = i, t = e;
        while (s < t && (text[s] == ' ' || text[s] == '\t')) ++s;
        while (t > s && (text[t - 1] == ' ' || text[t - 1] == '\t' || text[t - 1] == '\r')) --t;
        if (s < t && text[s] == '[') {
            char name[16];
            int ne = s + 1;
            while (ne < t && text[ne] != ']') ++ne;
            detail::copy(name, sizeof(name), text + s + 1, ne - s - 1);
            cur = nullptr;
            for (int ty = 0; ty < T_COUNT; ++ty)
                if (detail::same(name, typeKey(ty)) && d.n < MAX_ELEMS) { cur = &d.e[d.n++]; *cur = Elem(); cur->type = ty; }
        } else if (s < t && text[s] != '#' && text[s] != ';') {
            int eq = s;
            while (eq < t && text[eq] != '=') ++eq;
            if (eq < t) {
                char k[16], v[ARG_CAP];
                int ke = eq;
                while (ke > s && (text[ke - 1] == ' ' || text[ke - 1] == '\t')) --ke;
                int vs = eq + 1;
                while (vs < t && (text[vs] == ' ' || text[vs] == '\t')) ++vs;
                detail::copy(k, sizeof(k), text + s, ke - s);
                detail::copy(v, sizeof(v), text + vs, t - vs);
                if (cur) detail::elemKey(*cur, k, v);
                else detail::docKey(d, k, v);
            }
        }
        i = e + 1;
    }
    return d.name[0] != 0 || d.n > 0;
}

// Обратно в текст. Возвращает длину.
inline int write(const Doc& d, char* out, int cap) {
    if (!out || cap <= 0) return 0;
    detail::Out o{ out, cap, 0 };
    o.kv("name", d.name);
    o.put("size="); o.num(d.w); o.put("x"); o.num(d.h); o.put("\n");
    o.ki("card", d.card ? 1 : 0);
    o.col("bg", d.bg);
    for (int i = 0; i < d.n; ++i) {
        const Elem& e = d.e[i];
        o.put("\n["); o.put(typeKey(e.type)); o.put("]\n");
        o.ki("x", e.x); o.ki("y", e.y); o.ki("w", e.w); o.ki("h", e.h);
        o.col("color", e.color); o.col("bg", e.bg);
        if (e.type == T_TEXT || e.type == T_BUTTON || e.type == T_ICON) o.ki("size", e.size);
        if (e.type == T_RECT || e.type == T_BAR || e.type == T_IMAGE || e.type == T_BUTTON) o.ki("radius", e.radius);
        if (e.type == T_TEXT) { o.kv("align", alignKey(e.align)); o.ki("bold", e.bold ? 1 : 0); }
        if (e.type == T_BAR || e.type == T_RING) o.kv("source", sourceKey(e.source));
        if (e.text[0]) o.kv("text", e.text);
        if (e.arg[0]) o.kv("arg", e.arg);
    }
    out[o.n] = 0;
    return o.n;
}

// Подстановки в тексте: {время}, {дата}, {цп} и их английские имена. Чужие скобки остаются.
inline int expand(const char* t, const Values& v, char* out, int cap) {
    int k = 0;
    auto put = [&](const char* s) { s = ui::locale::part(s); while (*s && k < cap - 1) out[k++] = *s++; };
    auto putNum = [&](int n) { char b[12]; int i = 0; do { b[i++] = (char)('0' + n % 10); n /= 10; } while (n); while (i && k < cap - 1) out[k++] = b[--i]; };
    while (*t && k < cap - 1) {
        if (*t != '{') { out[k++] = *t++; continue; }
        const char* e = t + 1;
        while (*e && *e != '}') ++e;
        if (!*e) { put(t); break; }
        char key[32];
        detail::copy(key, sizeof(key), t + 1, (int)(e - t - 1));
        auto is = [&](const char* ru, const char* en) { return detail::same(key, ru) || detail::same(key, en); };
        char b[16]; int bk = 0;
        if (is("время", "time")) { detail::two(b, bk, v.hour); b[bk++] = ':'; detail::two(b, bk, v.minute); b[bk] = 0; put(b); }
        else if (is("часы", "hours")) { detail::two(b, bk, v.hour); b[bk] = 0; put(b); }
        else if (is("минуты", "minutes")) { detail::two(b, bk, v.minute); b[bk] = 0; put(b); }
        else if (is("секунды", "seconds")) { detail::two(b, bk, v.second); b[bk] = 0; put(b); }
        else if (is("дата", "date")) {
            detail::two(b, bk, v.day); b[bk++] = '.'; detail::two(b, bk, v.month); b[bk++] = '.'; b[bk] = 0; put(b); putNum(v.year);
        }
        else if (is("день", "day")) putNum(v.day);
        else if (is("месяц", "month")) put(v.monthName);
        else if (is("год", "year")) putNum(v.year);
        else if (is("день_недели", "weekday")) put(v.weekdayName);
        else if (is("цп", "cpu")) putNum(v.cpu);
        else if (is("память", "mem")) putNum(v.mem);
        else if (is("диск", "disk")) putNum(v.disk);
        else if (is("громкость", "volume")) putNum(v.volume);
        else if (is("пользователь", "user")) put(v.user);
        else { for (const char* c = t; c <= e && k < cap - 1; ++c) out[k++] = *c; }
        t = e + 1;
    }
    out[k] = 0;
    return k;
}

// Заполненность полоски или кольца, 0..1000.
inline int sourceValue(int s, const Values& v) {
    auto pct = [](int p) { return detail::clampi(p, 0, 100) * 10; };
    switch (s) {
        case S_CPU: return pct(v.cpu);
        case S_MEM: return pct(v.mem);
        case S_DISK: return pct(v.disk);
        case S_VOLUME: return pct(v.volume);
        case S_SECOND: return v.second * 1000 / 60;
        case S_HOUR: return (v.minute * 60 + v.second) * 1000 / 3600;
        case S_DAY: return (v.hour * 60 + v.minute) * 1000 / 1440;
        case S_YEAR: {
            static const int CUM[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
            int doy = CUM[detail::clampi(v.month, 1, 12) - 1] + v.day - 1;
            return doy * 1000 / 365;
        }
        default: return 0;
    }
}

// Новый элемент на месте: сразу видно, что он появился, и он не пустой.
inline Elem fresh(int type, int x, int y) {
    Elem e;
    e.type = type; e.x = x; e.y = y;
    switch (type) {
        case T_TEXT: e.w = 180; e.h = 36; e.size = 20; detail::copy(e.text, TEXT_CAP, "{время}", TEXT_CAP); break;
        case T_RECT: e.w = 120; e.h = 60; e.radius = 10; break;
        case T_CIRCLE: e.w = e.h = 60; break;
        case T_IMAGE: e.w = 120; e.h = 90; e.radius = 8; break;
        case T_BAR: e.w = 200; e.h = 14; e.radius = 7; e.source = S_CPU; break;
        case T_RING: e.w = e.h = 80; e.source = S_DAY; break;
        case T_ICON: e.w = e.h = 40; e.size = 32; detail::copy(e.arg, ARG_CAP, "star", ARG_CAP); break;
        case T_BUTTON: e.w = 140; e.h = 40; e.size = 16; e.radius = 10; detail::copy(e.text, TEXT_CAP, "Открыть", TEXT_CAP);
                       detail::copy(e.arg, ARG_CAP, "files", ARG_CAP); break;
        default: break;
    }
    return e;
}
}
