// ЫвакОС - список файлов системы (см. list.hpp).
#include "list.hpp"
#include "../lib/string.h"

namespace yvak::update {
namespace {
constexpr int FIRST_BOOT_TIMEOUT = 3;      // столько секунд меню ждёт клавишу после обновления

struct Out {
    char* b; u64 cap, n = 0; bool ok = true;
    Out(char* buf, u64 c) : b(buf), cap(c) {}
    Out& s(const char* t, u64 len) {
        if (!ok || n + len + 1 > cap) { ok = false; return *this; }
        memcpy(b + n, t, len); n += len; b[n] = 0;
        return *this;
    }
    Out& s(const char* t) { return s(t, strlen(t)); }
    Out& u(u64 v) {
        char t[24]; int k = 24;
        do { t[--k] = (char)('0' + v % 10); v /= 10; } while (v);
        return s(t + k, (u64)(24 - k));
    }
    i64 done() const { return ok ? (i64)n : -1; }
};

struct Str { const char* p; u64 n; };
bool starts(Str a, const char* w) { u64 l = strlen(w); return a.n >= l && !memcmp(a.p, w, l); }
bool same(Str a, const char* w) { return a.n == strlen(w) && !memcmp(a.p, w, a.n); }
Str trim(Str a) {
    while (a.n && (*a.p == ' ' || *a.p == '\t')) { ++a.p; --a.n; }
    while (a.n && (a.p[a.n - 1] == '\r' || a.p[a.n - 1] == ' ')) --a.n;
    return a;
}

struct Lines {
    const char* p; u64 left;
    bool next(Str& out) {
        if (!left) return false;
        u64 k = 0; while (k < left && p[k] != '\n') ++k;
        out = { p, k };
        u64 skip = k < left ? k + 1 : k;
        p += skip; left -= skip;
        return true;
    }
};
Str token(Str& a) {
    a = trim(a);
    u64 k = 0; while (k < a.n && a.p[k] != ' ') ++k;
    Str t{ a.p, k };
    a.p += k; a.n -= k;
    return t;
}
bool number(Str t, u64& out) {
    if (!t.n || t.n > 19) return false;
    out = 0;
    for (u64 i = 0; i < t.n; ++i) { if (t.p[i] < '0' || t.p[i] > '9') return false; out = out * 10 + (u64)(t.p[i] - '0'); }
    return true;
}
template <int N> bool copy(Str t, char (&out)[N]) {
    if (t.n >= (u64)N) return false;
    memcpy(out, t.p, t.n); out[t.n] = 0;
    return true;
}
bool digest(Str t, u8* out) {
    if (t.n != 64) return false;
    for (int i = 0; i < 64; ++i) {
        char c = t.p[i];
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return false;
        out[i / 2] = (u8)(out[i / 2] << 4 | v);
    }
    return true;
}
// Имя приходит из сети и с чужой флешки: только простые относительные пути.
bool goodName(const char* s) {
    if (!*s || *s == '/') return false;
    for (const char* c = s; *c; ++c) {
        bool part = c == s || c[-1] == '/';
        if (part && (*c == '.' || *c == '/')) return false;
        bool ok = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') ||
                  *c == '.' || *c == '-' || *c == '_' || *c == '/';
        if (!ok) return false;
    }
    return s[strlen(s) - 1] != '/';
}

struct Entry { u64 from = 0, body = 0, to = 0; bool ok = false; };   // строка с названием, тело, конец
// Пункт меню номер want: от строки с '/' до следующей такой.
Entry entry(const char* conf, u64 len, int want) {
    Entry e;
    Lines ls{ conf, len };
    Str l;
    for (int i = -1; ;) {
        u64 at = (u64)(ls.p - conf);
        if (!ls.next(l)) { if (e.ok) e.to = len; break; }
        if (!l.n || *l.p != '/') continue;
        if (++i == want) { e.ok = true; e.from = at; e.body = (u64)(ls.p - conf); }
        else if (e.ok) { e.to = at; break; }
    }
    return e;
}
bool option(const char* conf, u64 len, const char* key, Str& out) {
    Lines ls{ conf, len };
    Str l;
    while (ls.next(l)) { Str t = trim(l); if (starts(t, key)) { out = trim({ t.p + strlen(key), t.n - strlen(key) }); return true; } }
    return false;
}
void globals(Out& o, int timeout) {
    o.s("# ЫвакОС: этот файл пишет сама система при обновлении.\n"
        "# Меню загрузки: нажать любую клавишу, пока идёт отсчёт.\n"
        "timeout: ").u((u64)timeout).s("\nquiet: yes\n\n");
}
constexpr const char* TITLE = "/ЫвакОС ";
constexpr const char* PREV_TITLE = "/Прошлая версия: ЫвакОС ";

// Версия пункта: из слова files его списка не узнать, поэтому она стоит в названии.
Str titleVersion(const char* conf, const Entry& e) {
    Str t = trim({ conf + e.from, e.body - e.from });
    while (t.n && t.p[t.n - 1] == '\n') --t.n;
    t = trim(t);
    if (starts(t, PREV_TITLE)) return { t.p + strlen(PREV_TITLE), t.n - strlen(PREV_TITLE) };
    if (starts(t, TITLE)) return { t.p + strlen(TITLE), t.n - strlen(TITLE) };
    return { "", 0 };
}
}

bool parse(const char* text, u64 len, List& out) {
    out.version[0] = out.edition[0] = out.url[0] = out.news[0] = 0;
    out.build = out.iso = 0; out.n = 0;
    Lines ls{ text, len };
    Str l;
    if (!ls.next(l) || !same(trim(l), "YVAK-UPDATE 1")) return false;
    while (ls.next(l)) {
        Str rest = trim(l), key = token(rest);
        rest = trim(rest);
        if (same(key, "end")) return out.n > 0 && out.build && out.version[0] && out.edition[0];
        if (same(key, "version")) { if (!copy(rest, out.version)) return false; continue; }
        if (same(key, "edition")) { if (!copy(rest, out.edition)) return false; continue; }
        if (same(key, "url")) { if (!copy(rest, out.url)) return false; continue; }
        if (same(key, "news")) { if (!copy(rest, out.news)) out.news[0] = 0; continue; }
        if (same(key, "build")) { if (!number(rest, out.build)) return false; continue; }
        if (same(key, "iso")) { if (!number(rest, out.iso)) return false; continue; }
        Kind k;
        if (same(key, "file")) k = K_FILE;
        else if (same(key, "base")) k = K_BASE;
        else if (same(key, "conf")) k = K_CONF;
        else if (same(key, "idx")) k = K_IDX;
        else if (same(key, "head")) k = K_HEAD;
        else continue;                                     // строка из будущих версий
        if (out.n >= MAX_FILES) return false;
        Item& it = out.f[out.n];
        it = Item{};
        it.kind = k;
        Str sha = token(rest), size = token(rest), off = token(rest);
        rest = trim(rest);
        if (!digest(sha, it.sha) || !number(size, it.size) || !number(off, it.off)) return false;
        // path - место на диске, name - имя в выпуске; у свежей установки они совпадают.
        Str path = token(rest), name = token(rest);
        if (!copy(path, it.path) || !copy(name.n ? name : path, it.name)) return false;
        if (k == K_HEAD) { it.path[0] = 0; }
        else if (!goodName(it.path) || !goodName(it.name)) return false;
        if (out.iso && (it.off > out.iso || it.size > out.iso - it.off)) return false;
        ++out.n;
    }
    return false;                                          // нет строки end: список оборван
}

const Item* find(const List& l, const char* name) {
    for (int i = 0; i < l.n; ++i) if (l.f[i].kind == K_FILE && !strcmp(l.f[i].name, name)) return &l.f[i];
    return nullptr;
}
const Item* first(const List& l, Kind k) {
    for (int i = 0; i < l.n; ++i) if (l.f[i].kind == k) return &l.f[i];
    return nullptr;
}

void hex(const u8 sha[32], char out[65]) {
    for (int i = 0; i < 32; ++i) { out[i * 2] = "0123456789abcdef"[sha[i] >> 4]; out[i * 2 + 1] = "0123456789abcdef"[sha[i] & 15]; }
    out[64] = 0;
}

u64 plan(List& next, const List* cur) {
    constexpr int SHORT_SHA = 16, EXT_MAX = 8;
    u64 need = 0;
    for (int i = 0; i < next.n; ++i) {
        Item& it = next.f[i];
        if (it.kind != K_FILE) continue;
        it.have = false;
        for (int k = 0; cur && k < cur->n && !it.have; ++k) {
            const Item& c = cur->f[k];
            if (c.kind != K_FILE || c.size != it.size || memcmp(c.sha, it.sha, 32)) continue;
            memcpy(it.path, c.path, NAME_CAP);
            it.have = true;
        }
        if (it.have) continue;
        char h[65]; hex(it.sha, h);
        const char* ext = "";
        for (const char* c = it.name; *c; ++c) { if (*c == '.') ext = c; else if (*c == '/') ext = ""; }
        if (strlen(ext) > EXT_MAX) ext = "";
        memcpy(it.path, "os/", 3);
        memcpy(it.path + 3, h, SHORT_SHA);
        memcpy(it.path + 3 + SHORT_SHA, ext, strlen(ext) + 1);
        // Один и тот же файл под двумя именами качаем один раз.
        for (int k = 0; k < i && !it.have; ++k)
            it.have = next.f[k].kind == K_FILE && !strcmp(next.f[k].path, it.path);
        if (!it.have) need += it.size;
    }
    return need;
}

i64 renderList(const List& l, char* out, u64 cap) {
    static const char* const KEYS[] = { "file ", "base ", "conf ", "idx ", "head " };
    Out o(out, cap);
    o.s("YVAK-UPDATE 1\nversion ").s(l.version).s("\nbuild ").u(l.build).s("\nedition ").s(l.edition).s("\niso 0\n");
    for (int i = 0; i < l.n; ++i) {
        const Item& it = l.f[i];
        if (it.kind != K_FILE) continue;                   // загрузчик и шаблоны на диске ни к чему
        char h[65]; hex(it.sha, h);
        o.s(KEYS[it.kind]).s(h).s(" ").u(it.size).s(" 0 ").s(it.path).s(" ").s(it.name).s("\n");
    }
    return o.s("end\n").done();
}

i64 renderIdx(const List& l, const char* idx, u64 len, char* out, u64 cap) {
    Out o(out, cap);
    Lines ls{ idx, len };
    Str s;
    while (ls.next(s)) {
        u64 tab = 0; while (tab < s.n && s.p[tab] != '\t') ++tab;
        if (tab >= s.n) continue;
        char name[NAME_CAP] = "boot/";
        if (tab + 5 >= NAME_CAP) return -1;
        memcpy(name + 5, s.p, tab); name[5 + tab] = 0;
        const Item* it = find(l, name);
        if (!it) return -1;
        o.s(it->path).s(s.p + tab, s.n - tab).s("\n");
    }
    return o.done();
}

i64 renderConf(const List& next, const char* conf, u64 len, const char* old, u64 oldLen,
               const List* oldList, char* out, u64 cap) {
    Out o(out, cap);
    globals(o, FIRST_BOOT_TIMEOUT);
    Entry e = entry(conf, len, 0);
    if (!e.ok) return -1;
    Entry prev = old ? entry(old, oldLen, 0) : Entry{};
    Str res{}, words{};
    bool keepRes = prev.ok && option(old + prev.body, prev.to - prev.body, "resolution:", res);
    // Свои слова cmdline (profile, splash) переезжают, если сборка та же самая.
    bool keepWords = prev.ok && oldList && !strcmp(oldList->edition, next.edition) &&
                     option(old + prev.body, prev.to - prev.body, "cmdline:", words);
    o.s(TITLE).s(next.version).s("\n");
    Lines ls{ conf + e.body, e.to - e.body };
    Str l;
    bool kernel = false, cmd = false;
    while (ls.next(l)) {
        Str t = trim(l);
        if (!t.n || *t.p == '#') continue;
        if (starts(t, "resolution:") && keepRes) { o.s("    resolution: ").s(res.p, res.n).s("\n"); continue; }
        if (starts(t, "cmdline:")) {
            Str w = keepWords ? words : trim({ t.p + 8, t.n - 8 });
            o.s("    cmdline:");
            for (Str one = token(w); one.n; one = token(w))
                if (!starts(one, "files=") && !starts(one, "idx=")) o.s(" ").s(one.p, one.n);
            o.s(" files=os/").u(next.build).s(".txt idx=os/").u(next.build).s(".idx\n");
            cmd = true;
            continue;
        }
        static constexpr char AT[] = "boot():/";
        u64 at = 0; while (at + sizeof(AT) - 1 <= t.n && memcmp(t.p + at, AT, sizeof(AT) - 1)) ++at;
        if (at + sizeof(AT) - 1 > t.n) { o.s("    ").s(t.p, t.n).s("\n"); continue; }
        at += sizeof(AT) - 1;
        char name[NAME_CAP];
        if (!copy(Str{ t.p + at, t.n - at }, name)) return -1;
        const Item* it = find(next, name);
        if (!it) return -1;                                // пункт ссылается на то, чего нет
        if (starts(t, "path:")) kernel = true;
        o.s("    ").s(t.p, at).s(it->path).s("\n");
    }
    if (!kernel || !cmd) return -1;
    if (prev.ok) {
        Str v = titleVersion(old, prev);
        o.s("\n").s(PREV_TITLE);
        if (oldList) o.s(oldList->version); else o.s(v.p, v.n);
        o.s("\n").s(old + prev.body, prev.to - prev.body);
        if (o.ok && o.n && o.b[o.n - 1] != '\n') o.s("\n");
    }
    return o.done();
}

bool hasPrevious(const char* conf, u64 len) { return entry(conf, len, 1).ok; }

bool runsSecond(const char* conf, u64 len, const char* listPath) {
    auto runs = [&](int i) {
        Entry e = entry(conf, len, i);
        Str w{};
        if (!e.ok || !option(conf + e.body, e.to - e.body, "cmdline:", w)) return false;
        for (Str one = token(w); one.n; one = token(w))
            if (starts(one, "files=")) return same({ one.p + 6, one.n - 6 }, listPath);
        return !strcmp(listPath, FRESH_LIST);
    };
    return !runs(0) && runs(1);
}

i64 renderSingle(const char* conf, u64 len, char* out, u64 cap) {
    Entry a = entry(conf, len, 0);
    if (!a.ok) return -1;
    Out o(out, cap);
    globals(o, FIRST_BOOT_TIMEOUT);
    return o.s(conf + a.from, a.to - a.from).done();
}

i64 renderSwap(const char* conf, u64 len, char* out, u64 cap) {
    Entry a = entry(conf, len, 0), b = entry(conf, len, 1);
    if (!a.ok || !b.ok) return -1;
    Out o(out, cap);
    globals(o, FIRST_BOOT_TIMEOUT);
    Str va = titleVersion(conf, a), vb = titleVersion(conf, b);
    o.s(TITLE).s(vb.p, vb.n).s("\n").s(conf + b.body, b.to - b.body);
    if (o.ok && o.b[o.n - 1] != '\n') o.s("\n");
    o.s(PREV_TITLE).s(va.p, va.n).s("\n").s(conf + a.body, a.to - a.body);
    return o.done();
}

i64 renderTimeout(const char* conf, u64 len, int seconds, char* out, u64 cap) {
    Out o(out, cap);
    Lines ls{ conf, len };
    Str l;
    bool done = false;
    while (ls.next(l)) {
        if (!done && starts(l, "timeout:")) { o.s("timeout: ").u((u64)seconds).s("\n"); done = true; }
        else o.s(l.p, l.n).s("\n");
    }
    return done ? o.done() : -1;
}

bool word(const char* cmdline, const char* key, char* out, int cap) {
    u64 kl = strlen(key);
    for (Str a{ cmdline, cmdline ? strlen(cmdline) : 0 }; a.n;) {
        Str t = token(a);
        if (!t.n) break;
        if (t.n <= kl || memcmp(t.p, key, kl) || t.p[kl] != '=') continue;
        u64 n = t.n - kl - 1;
        if (n >= (u64)cap) return false;
        memcpy(out, t.p + kl + 1, n); out[n] = 0;
        return true;
    }
    return false;
}
}
