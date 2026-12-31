// ЫвакОС - настройки рабочего стола: /etc/desk.conf, строки "ключ=значение".
#include "ownfonts.hpp"
#include "desk.hpp"
#include "../lib/string.h"
#include "../fs/writeback.hpp"
#include "../apps/shell.hpp"

namespace yvak::desk {
namespace {
constexpr int MAX = 256;
struct Entry { char key[40]; char val[200]; };
Entry g_e[MAX];
int g_n = 0;
bool g_loaded = false;
const char* PATH = "/etc/desk.conf";

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
// Значения приходят и из сети (названия страниц, имена): перевод строки добавил бы чужую настройку.
void oneLine(char* s) { for (; *s; ++s) if ((u8)*s < 32) *s = ' '; }
bool eq(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }

// Системные ключи общие и живут в /etc/desk.conf: железо, загрузка, пароли и всё,
// что видно до выбора пользователя. Остальное у каждого своё: ~/.ывак/desk.conf.
bool isSystemKey(const char* k) {
    static const char* const SYS[] = { "display.", "snd.", "sound.", "touch.", "touchpad.", "mouse.", "board.",
        "pass", "boot.", "tz", "gfx.", "power.", "net.", "wifi.", "vpn.", "linux.", "profile.", "full.",
        "diag.", "fps", "lock.", "anim.login", "install.", "ntp.", "admin.", nullptr };
    for (int i = 0; SYS[i]; ++i) {
        int n = (int)strlen(SYS[i]);
        if (!strncmp(k, SYS[i], (u64)n)) return true;
    }
    return false;
}

// Образец для нового пользователя: свои ключи, которые лежали в /etc до разделения.
Entry g_tpl[MAX];
int g_ntpl = 0;

bool userPath(char* out, int cap) {
    const char* home = shell::userHome();
    if (!shell::hasUser() || !home[0] || !strcmp(home, "/")) return false;
    scopy(out, home, cap);
    int l = (int)strlen(out);
    scopy(out + l, "/.ывак/desk.conf", cap - l);
    return true;
}

// Строки "ключ=значение" файла в таблицу. keep(ключ) решает, брать ли.
template <typename Keep>
void parseInto(fs::Node* f, Entry* tab, int& n, Keep keep) {
    if (!f || f->isDir) return;
    if (!f->data && f->ext) fs::load(f);
    if (!f->data) return;
    u64 i = 0;
    while (i < f->size && n < MAX) {
        u64 e = i;
        while (e < f->size && f->data[e] != '\n') ++e;
        u64 eqp = i;
        while (eqp < e && f->data[eqp] != '=') ++eqp;
        if (eqp < e && f->data[i] != '#') {
            Entry en;
            int k = 0;
            for (u64 j = i; j < eqp && k < 39; ++j) en.key[k++] = f->data[j];
            en.key[k] = 0;
            k = 0;
            for (u64 j = eqp + 1; j < e && k < 199; ++j) en.val[k++] = f->data[j];
            en.val[k] = 0;
            if (keep(en.key)) {
                int at = n;
                for (int q = 0; q < n; ++q) if (eq(tab[q].key, en.key)) at = q;
                tab[at] = en;
                if (at == n) ++n;
            }
        }
        i = e + 1;
    }
}

// Тут суммы паролей. Файл от прошлых версий лежит открытым, поэтому и при чтении тоже.
void guard(fs::Node* f) {
    if (!f) return;
    f->flags |= fs::NF_SYSTEM; f->mode = 0600; f->uid = f->gid = 0;
}

void load() {
    g_loaded = true;
    g_n = 0; g_ntpl = 0;
    fs::Node* sys = fs::resolve(PATH, nullptr);
    guard(sys);
    parseInto(sys, g_e, g_n, [](const char* k) { return isSystemKey(k); });
    parseInto(sys, g_tpl, g_ntpl, [](const char* k) { return !isSystemKey(k); });
    char up[200];
    fs::Node* uf = userPath(up, sizeof(up)) ? fs::resolve(up, nullptr) : nullptr;
    if (uf) parseInto(uf, g_e, g_n, [](const char* k) { return !isSystemKey(k); });
    else for (int i = 0; i < g_ntpl && g_n < MAX; ++i) g_e[g_n++] = g_tpl[i];   // первый вход: как было у всех
}

int putEntry(char* buf, int p, const Entry& e) {
    for (const char* c = e.key; *c; ++c) buf[p++] = *c;
    buf[p++] = '=';
    for (const char* c = e.val; *c; ++c) buf[p++] = *c;
    buf[p++] = '\n';
    return p;
}

void save() {
    char* buf = (char*)allocBytes((u64)MAX * 250);
    if (!buf) return;
    int p = 0;
    for (const char* c = "# Общие настройки ЫвакОС: железо, загрузка, вход\n"; *c; ++c) buf[p++] = *c;
    for (int i = 0; i < g_n; ++i) if (isSystemKey(g_e[i].key)) p = putEntry(buf, p, g_e[i]);
    for (int i = 0; i < g_ntpl; ++i) p = putEntry(buf, p, g_tpl[i]);
    fs::Node* f = fs::writePath(PATH, buf, (u64)p);
    guard(f);
    char up[200];
    if (userPath(up, sizeof(up))) {
        p = 0;
        for (const char* c = "# Настройки пользователя (правятся из приложения Настройки)\n"; *c; ++c) buf[p++] = *c;
        for (int i = 0; i < g_n; ++i) if (!isSystemKey(g_e[i].key)) p = putEntry(buf, p, g_e[i]);
        fs::writeLater(up, buf, (u64)p);
    }
    freeBytes(buf);
}

Entry* findE(const char* key) {
    if (!g_loaded) load();
    for (int i = 0; i < g_n; ++i) if (eq(g_e[i].key, key)) return &g_e[i];
    return nullptr;
}
}

// Таблица полна: уступает самое старое запомненное место окна. До 2.0 их плодил браузер,
// по одному на заголовок каждой страницы, и новые настройки молча не сохранялись.
static void dropOldPlace() {
    for (int i = 0; i < g_n; ++i) {
        if (strncmp(g_e[i].key, "win.", 4)) continue;
        for (int k = i; k + 1 < g_n; ++k) g_e[k] = g_e[k + 1];
        --g_n;
        return;
    }
}

// Пользователь сменился: перечитать, свои ключи теперь из его дома.
void cfgReload() { load(); setUiFont(fontChosen("ui.font", 0)); }

const char* cfg(const char* key, const char* def) {
    Entry* e = findE(key);
    return e ? e->val : def;
}

int zoomFont(int size, int dir, int def) {
    static const int S[] = { 10, 11, 12, 13, 14, 15, 16, 18, 20, 22, 24, 28, 32 };
    constexpr int N = sizeof(S) / sizeof(S[0]);
    if (dir == 0) return def;
    int idx = 0;
    for (int i = 0; i < N; ++i) if (S[i] <= size) idx = i;
    idx += dir > 0 ? 1 : -1;
    if (idx < 0) idx = 0;
    if (idx >= N) idx = N - 1;
    return S[idx];
}

void cfgRebasePaths(const char* from, const char* to) {
    if (!g_loaded) load();
    int fromLen = (int)strlen(from), toLen = (int)strlen(to);
    bool changed = false;
    for (int i = 0; i < g_n; ++i) {
        char* val = g_e[i].val;
        if (strncmp(val, from, fromLen)) continue;
        int tail = (int)strlen(val + fromLen);
        if (toLen + tail >= (int)sizeof(g_e[i].val)) continue;
        memmove(val + toLen, val + fromLen, (u64)tail + 1);
        memcpy(val, to, (u64)toLen);
        changed = true;
    }
    if (changed) save();
}

int cfgInt(const char* key, int def) {
    Entry* e = findE(key);
    if (!e || !e->val[0]) return def;
    int v = 0, sign = 1, i = 0;
    if (e->val[0] == '-') { sign = -1; i = 1; }
    for (; e->val[i] >= '0' && e->val[i] <= '9'; ++i) v = v * 10 + (e->val[i] - '0');
    return v * sign;
}

void setCfg(const char* key, const char* rawValue) {
    Entry clean;
    scopy(clean.key, key, sizeof(clean.key));
    scopy(clean.val, rawValue, sizeof(clean.val));
    oneLine(clean.key); oneLine(clean.val);
    for (char* c = clean.key; *c; ++c) if (*c == '=') *c = ' ';
    key = clean.key;
    const char* value = clean.val;
    Entry* e = findE(key);
    if (e && eq(e->val, value)) return;
    if (!e) {
        if (g_n >= MAX) dropOldPlace();
        if (g_n >= MAX) return;
        e = &g_e[g_n++];
        scopy(e->key, key, sizeof(e->key));
    }
    scopy(e->val, value, sizeof(e->val));
    save();
}

void setCfgInt(const char* key, int value) {
    char b[16]; int k = 0;
    unsigned v = value < 0 ? (unsigned)-value : (unsigned)value;
    char t[12]; int tk = 0;
    do { t[tk++] = (char)('0' + v % 10); v /= 10; } while (v);
    if (value < 0) b[k++] = '-';
    while (tk) b[k++] = t[--tk];
    b[k] = 0;
    setCfg(key, b);
}
}
