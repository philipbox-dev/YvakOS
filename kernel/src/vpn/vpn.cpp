// ЫвакОС - служба VPN (см. vpn.hpp). Один поток: скачивает подписки, держит sing-box
// живым, включает и снимает перенаправление TCP, раз в несколько секунд спрашивает
// у sing-box (clash_api), какой сервер сейчас и какие задержки.
#include "vpn.hpp"
#include "clash_json.hpp"
#include "../net/tls.hpp"
#include "singbox_conf.hpp"
#include "userinfo.hpp"
#include "../drivers/rtc.hpp"
#include "../fs/mount.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/klog.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"
#include "../lx/lx.hpp"
#include "../mem/heap.hpp"
#include "../net/http.hpp"
#include "../net/net.hpp"
#include "../sched/sched.hpp"
#include "../cpu/pit.hpp"
#include "../fs/linuxpack.hpp"

namespace yvak::vpn {
namespace {
constexpr u16 REDIRECT_PORT = 12345, API_PORT = 9090;
constexpr const char* DIR = "/home/.vpn";
constexpr const char* INNER = "/media/vpn";          // так папку видит sing-box
constexpr const char* UA = "v2rayN/7.0";             // панели отдают на него список ссылок
constexpr u64 TICK_MS = 500, POLL_MS = 3000, API_WAIT_MS = 15000, RETRY_MIN_MS = 5000, RETRY_MAX_MS = 60000;
constexpr u64 MAX_BODY = 4u << 20;
constexpr int CONF_CAP = 512 * 1024;

struct Sub { u32 id; SubInfo info; };

// Копия строки с обрезкой и нулём в конце.
void strncpyz(char* out, const char* s, u64 cap) {
    if (!cap) return;
    u64 k = 0;
    while (s && s[k] && k < cap - 1) { out[k] = s[k]; ++k; }
    out[k] = 0;
}

u64 nowMs() { u64 hz = pit::hz() ? pit::hz() : 1000; return pit::ticks() * 1000 / hz; }

Mutex g_lk;
Sub g_subs[MAX_SUBS];
int g_nsubs = 0;
u32 g_nextId = 1;
Server* g_servers = nullptr;
char (*g_names)[STR] = nullptr;
int g_delay[MAX_SERVERS];
int g_nserv = 0;
char g_now[STR] = "", g_selected[STR] = "";
volatile bool g_want = false, g_refresh = false, g_test = false, g_selectPending = false;
State g_state = ST_OFF;
char g_stateText[160] = "выключено";
u64 g_ver = 1;
int g_tid = -1, g_pid = -1;
u64 g_retryAt = 0, g_retryGap = RETRY_MIN_MS;

void bump() { ++g_ver; }
void wake() { if (g_tid >= 0) sched::wake(g_tid); }

void setState(State s, const char* text) {
    MutexGuard g(g_lk);
    g_state = s;
    strncpyz(g_stateText, text, sizeof g_stateText);
    bump();
}

void join(char* out, int cap, const char* a, const char* b) {
    int k = 0;
    for (const char* p = a; *p && k < cap - 1; ++p) out[k++] = *p;
    for (const char* p = b; p && *p && k < cap - 1; ++p) out[k++] = *p;
    out[k] = 0;
}

// ---- файлы ----
bool writeFile(const char* name, const char* data, u64 n) {
    char path[160];
    join(path, sizeof path, DIR, name);
    if (!fs::mkdirs(DIR)) return false;
    fs::Node* f = fs::resolve(path, nullptr);
    if (f) return fs::write(f, data, n, false);
    return fs::writePath(path, data, n) != nullptr;
}

char* readFile(const char* name, u64& n) {
    char path[160];
    join(path, sizeof path, DIR, name);
    fs::Node* f = fs::resolve(path, nullptr);
    return f && !f->isDir ? fs::readTemp(f, n) : nullptr;
}

void cacheName(u32 id, char* out, int cap) {
    char d[12];
    int n = 0;
    do { d[n++] = (char)('0' + id % 10); id /= 10; } while (id);
    char t[24] = "/sub-";
    int k = 5;
    while (n) t[k++] = d[--n];
    t[k] = 0;
    join(out, cap, t, ".txt");
}

// subs.txt: id, имя, адрес, серверов, пропущено, трафик - через табуляцию.
void saveSubs() {
    static char b[MAX_SUBS * 900];
    int k = 0;
    auto put = [&](const char* s) { while (*s && k < (int)sizeof b - 2) b[k++] = *s++; };
    auto num = [&](u32 v) { char d[12]; int n = 0; do { d[n++] = (char)('0' + v % 10); v /= 10; } while (v); while (n) b[k++] = d[--n]; };
    {
        MutexGuard g(g_lk);
        for (int i = 0; i < g_nsubs; ++i) {
            const Sub& s = g_subs[i];
            num(s.id); put("\t"); put(s.info.name); put("\t"); put(s.info.url); put("\t");
            num((u32)s.info.servers); put("\t"); num((u32)s.info.skipped); put("\t"); put(s.info.traffic); put("\n");
        }
    }
    writeFile("/subs.txt", b, (u64)k);
}

void loadSubs() {
    u64 n = 0;
    char* t = readFile("/subs.txt", n);
    if (!t) return;
    MutexGuard g(g_lk);
    g_nsubs = 0;
    for (u64 i = 0; i < n && g_nsubs < MAX_SUBS;) {
        u64 e = i;
        while (e < n && t[e] != '\n') ++e;
        const char* f[6] = {};
        int lens[6] = {};
        int nf = 0;
        for (u64 p = i; p <= e && nf < 6;) {
            u64 q = p;
            while (q < e && t[q] != '\t') ++q;
            f[nf] = t + p;
            lens[nf++] = (int)(q - p);
            p = q + 1;
        }
        if (nf >= 3) {
            Sub& s = g_subs[g_nsubs++];
            s = Sub{};
            u32 id = 0;
            for (int j = 0; j < lens[0]; ++j) if (f[0][j] >= '0' && f[0][j] <= '9') id = id * 10 + (u32)(f[0][j] - '0');
            s.id = id;
            if (id >= g_nextId) g_nextId = id + 1;
            auto cp = [](char* o, int cap, const char* src, int len) { int k = 0; for (; k < len && k < cap - 1; ++k) o[k] = src[k]; o[k] = 0; };
            cp(s.info.name, sizeof s.info.name, f[1], lens[1]);
            cp(s.info.url, sizeof s.info.url, f[2], lens[2]);
            auto toInt = [](const char* src, int len) { int v = 0; for (int j = 0; j < len; ++j) if (src[j] >= '0' && src[j] <= '9') v = v * 10 + (src[j] - '0'); return v; };
            if (nf > 3) s.info.servers = toInt(f[3], lens[3]);
            if (nf > 4) s.info.skipped = toInt(f[4], lens[4]);
            if (nf > 5) cp(s.info.traffic, sizeof s.info.traffic, f[5], lens[5]);
            strncpyz(s.info.status, "из кеша", sizeof s.info.status);
        }
        i = e + 1;
    }
    heap::kfree(t);
}

void saveState() {
    char b[STR + 32];
    MutexGuard g(g_lk);
    join(b, sizeof b, g_want ? "on=1\nselected=" : "on=0\nselected=", g_selected);
    int k = (int)strlen(b);
    b[k++] = '\n';
    writeFile("/state.txt", b, (u64)k);
}

void loadState() {
    u64 n = 0;
    char* t = readFile("/state.txt", n);
    if (!t) return;
    MutexGuard g(g_lk);
    for (u64 i = 0; i < n;) {
        u64 e = i;
        while (e < n && t[e] != '\n') ++e;
        if (e - i >= 4 && !strncmp(t + i, "on=1", 4)) g_want = true;
        if (e - i > 9 && !strncmp(t + i, "selected=", 9)) {
            int k = 0;
            for (u64 j = i + 9; j < e && k < STR - 1; ++j) g_selected[k++] = t[j];
            g_selected[k] = 0;
        }
        i = e + 1;
    }
    heap::kfree(t);
}

// ---- серверы из сохранённых подписок ----
void rebuildServers() {
    static Server tmp[MAX_SERVERS];
    static char tmpNames[MAX_SERVERS][STR];
    int total = 0;
    u32 ids[MAX_SUBS];
    int nsub;
    {
        MutexGuard g(g_lk);
        nsub = g_nsubs;
        for (int i = 0; i < nsub; ++i) ids[i] = g_subs[i].id;
    }
    for (int i = 0; i < nsub && total < MAX_SERVERS; ++i) {
        char name[32];
        cacheName(ids[i], name, sizeof name);
        u64 n = 0;
        char* body = readFile(name, n);
        if (!body) continue;
        char* scratch = static_cast<char*>(heap::kmalloc(n + 1));
        if (scratch) {
            ParseResult r = parseSubscription(body, (int)n, scratch, (int)n + 1, tmp + total, MAX_SERVERS - total);
            total += r.servers;
            heap::kfree(scratch);
        }
        heap::kfree(body);
    }
    uniqueNames(tmp, total, tmpNames);
    MutexGuard g(g_lk);
    for (int i = 0; i < total; ++i) {
        g_servers[i] = tmp[i];
        memcpy(g_names[i], tmpNames[i], STR);
        g_delay[i] = -1;
    }
    g_nserv = total;
    bump();
}

// Имя для подписки без имени: из profile-title или из адреса.
void nameFromUrl(const char* url, char* out, int cap) {
    const char* p = url;
    for (const char* q = url; *q; ++q) if (q[0] == '/' && q[1] == '/') { p = q + 2; break; }
    int k = 0;
    while (*p && *p != '/' && *p != ':' && *p != '?' && k < cap - 1) out[k++] = *p++;
    out[k] = 0;
}

void fetchSub(int idx) {
    char url[512];
    u32 id;
    {
        MutexGuard g(g_lk);
        if (idx >= g_nsubs) return;
        strncpyz(url, g_subs[idx].info.url, sizeof url);
        id = g_subs[idx].id;
        strncpyz(g_subs[idx].info.status, "скачиваю...", sizeof g_subs[idx].info.status);
        bump();
    }
    net::http::Options o;
    o.userAgent = UA;
    o.wantHeader = "subscription-userinfo";
    o.maxBody = MAX_BODY;
    static net::http::Response r;
    r = net::http::Response{};
    bool ok = net::http::get(url, r, o) && r.status == 200 && r.len;
    if (!ok) {
        // Через VPN не вышло (или он и не работает) - напрямую.
        net::http::free(r);
        r = net::http::Response{};
        o.direct = true;
        ok = net::http::get(url, r, o) && r.status == 200 && r.len;
    }
    char status[96];
    int servers = 0, skipped = 0;
    char traffic[96] = "";
    if (ok) {
        static Server probe[MAX_SERVERS];
        char* scratch = static_cast<char*>(heap::kmalloc(r.len + 1));
        ParseResult pr{};
        if (scratch) {
            pr = parseSubscription(reinterpret_cast<const char*>(r.body), (int)r.len, scratch, (int)r.len + 1, probe, MAX_SERVERS);
            heap::kfree(scratch);
        }
        servers = pr.servers;
        skipped = pr.skipped;
        if (servers) {
            char name[32];
            cacheName(id, name, sizeof name);
            writeFile(name, reinterpret_cast<const char*>(r.body), r.len);
            strncpyz(status, "обновлена", sizeof status);
        } else strncpyz(status, "в ответе нет ссылок vless:// или hysteria2://", sizeof status);
        UserInfo u = parseUserInfo(r.header);
        if (u.valid) {
            int k = formatTraffic(u, traffic, sizeof traffic);
            if (u.expire && k < (int)sizeof traffic - 20) {
                // Время Unix, а часы ЫвакОС считают от 2000 года.
                constexpr u64 UNIX_2000 = 946684800;
                rtc::DateTime d = rtc::fromEpoch(u.expire > UNIX_2000 ? u.expire - UNIX_2000 : 0);
                char tail[24] = ", до ";
                int t = (int)strlen(tail);
                auto two = [&](int v) { tail[t++] = (char)('0' + v / 10 % 10); tail[t++] = (char)('0' + v % 10); };
                two(d.day); tail[t++] = '.'; two(d.month); tail[t++] = '.'; two(d.year / 100); two(d.year % 100);
                tail[t] = 0;
                strncpyz(traffic + k, tail, (u64)((int)sizeof traffic - k));
            }
        }
        klog::f("vpn: подписка %u: серверов %d, пропущено %d\n", (unsigned)id, servers, skipped);
    } else {
        join(status, sizeof status, "ошибка: ", r.error[0] ? r.error : "сервер не ответил 200");
        klog::f("vpn: подписка %u не скачалась: %s (код %d)\n", (unsigned)id, r.error, r.status);
    }
    net::http::free(r);
    {
        MutexGuard g(g_lk);
        if (idx < g_nsubs && g_subs[idx].id == id) {
            Sub& s = g_subs[idx];
            strncpyz(s.info.status, status, sizeof s.info.status);
            if (servers) { s.info.servers = servers; s.info.skipped = skipped; }
            if (traffic[0]) strncpyz(s.info.traffic, traffic, sizeof s.info.traffic);
        }
        bump();
    }
}

void refreshAll() {
    int n;
    { MutexGuard g(g_lk); n = g_nsubs; }
    for (int i = 0; i < n; ++i) fetchSub(i);
    saveSubs();
    rebuildServers();
}

// ---- sing-box ----
bool exists(const char* path) { fs::Node* n = fs::resolve(path, nullptr); return n && !n->isDir; }

// Корень Linux, где есть sing-box (или куда положить свой из /home/.vpn/sing-box).
bool findBinary(char* root, int rootCap, char* path, int pathCap) {
    linuxpack::mountAll();
    static const char* const ROOTS[] = { "/linux/debian", "/home/linux/debian" };
    bool own = exists("/home/.vpn/sing-box");
    for (const char* r : ROOTS) {
        char p[200];
        join(p, sizeof p, r, "/usr/local/bin/sing-box");
        char shell[200];
        join(shell, sizeof shell, r, "/etc/ssl/certs/ca-certificates.crt");
        if (!exists(p) && !(own && exists(shell))) continue;
        strncpyz(root, r, (u64)rootCap);
        if (own) join(path, pathCap, INNER, "/sing-box");
        else strncpyz(path, "/usr/local/bin/sing-box", (u64)pathCap);
        return true;
    }
    return false;
}

// Новый при каждом включении компьютера.
const char* apiSecret() {
    static char s[33] = "";
    if (s[0]) return s;
    u8 r[16];
    net::tls::randomBytes(r, sizeof r);
    for (int i = 0; i < 32; ++i) s[i] = "0123456789abcdef"[r[i / 2] >> (i & 1 ? 0 : 4) & 15];
    return s;
}

bool writeConfig() {
    char* conf = static_cast<char*>(heap::kmalloc(CONF_CAP));
    if (!conf) return false;
    ConfOptions o;
    o.redirectPort = REDIRECT_PORT;
    o.apiPort = API_PORT;
    o.secret = apiSecret();
    char sel[STR];
    char cache[64];
    join(cache, sizeof cache, INNER, "/cache.db");
    o.cachePath = cache;
    int len;
    {
        MutexGuard g(g_lk);
        strncpyz(sel, g_selected, sizeof sel);
        bool known = false;
        for (int i = 0; i < g_nserv && !known; ++i) known = !strcmp(g_names[i], sel);
        o.selected = known ? sel : nullptr;
        len = buildConfig(g_servers, g_nserv, g_names, o, conf, CONF_CAP);
    }
    bool ok = len > 0 && writeFile("/config.json", conf, (u64)len);
    heap::kfree(conf);
    return ok;
}

bool apiGet(const char* path, net::http::Response& r, const char* method = "GET", const char* body = nullptr) {
    char url[300];
    join(url, sizeof url, "http://127.0.0.1:9090", path);
    net::http::Options o;
    o.method = method;
    o.postData = body;
    o.postType = "application/json";
    o.maxRedirects = 0;
    o.quiet = true;                 // своя служба на этом же компьютере, четыре раза в секунду
    char auth[80];
    join(auth, sizeof auth, "Authorization: Bearer ", apiSecret());
    join(auth + strlen(auth), (int)(sizeof auth - strlen(auth)), "\r\n", "");
    o.headers = auth;
    r = net::http::Response{};
    return net::http::get(url, r, o) && r.status >= 200 && r.status < 300;
}

void pumpOutput() {
    if (g_pid < 0) return;
    static char buf[2048];
    for (int round = 0; round < 8; ++round) {
        int k = lx::readOutput(g_pid, buf, sizeof buf - 1);
        if (k <= 0) return;
        buf[k] = 0;
        // По строке: так журнал остаётся читаемым.
        char* p = buf;
        while (*p) {
            char* e = p;
            while (*e && *e != '\n') ++e;
            bool more = *e != 0;
            *e = 0;
            if (*p) klog::f("vpn: sing-box: %s\n", p);
            p = more ? e + 1 : e;
        }
    }
}

void stopSingBox(const char* why) {
    net::tcpSetRedirect(0);
    if (g_pid >= 0) {
        pumpOutput();
        lx::kill(g_pid);
        for (int i = 0; i < 40 && lx::running(g_pid); ++i) sched::nap(50);
        lx::reap(g_pid);
        g_pid = -1;
    }
    klog::f("vpn: остановлен (%s)\n", why);
}

void startSingBox() {
    if (!g_nserv) {
        int nsubs;
        { MutexGuard g(g_lk); nsubs = g_nsubs; }
        if (!nsubs) { setState(ST_FAILED, "нет подписок: добавьте ссылку"); return; }
        setState(ST_STARTING, "скачиваю подписки...");
        refreshAll();
        if (!g_nserv) { setState(ST_FAILED, "в подписках нет подходящих серверов"); return; }
    }
    char root[64], bin[64];
    if (!findBinary(root, sizeof root, bin, sizeof bin)) { setState(ST_FAILED, "sing-box не найден: нужен корень Linux с ним"); return; }
    if (!writeConfig()) { setState(ST_FAILED, "не записался конфиг в /home/.vpn"); return; }
    setState(ST_STARTING, "запускаю sing-box...");
    char conf[64];
    join(conf, sizeof conf, INNER, "/config.json");
    const char* argv[] = { "sing-box", "run", "-c", conf, "--disable-color" };
    const lx::Mount mounts[] = { { INNER, DIR } };
    char err[160] = {};
    char mediaDir[96];
    join(mediaDir, sizeof mediaDir, root, "/media");
    if (!fs::resolve(mediaDir, nullptr)) fs::mkdirs(mediaDir);
    g_pid = lx::spawnMounted(root, bin, INNER, 5, argv, mounts, 1, err, sizeof err);
    if (g_pid < 0) {
        char t[160];
        join(t, sizeof t, "sing-box не запустился: ", err);
        setState(ST_FAILED, t);
        klog::f("vpn: %s\n", t);
        return;
    }
    lx::setVpnDirect(g_pid);
    klog::f("vpn: sing-box pid %d, серверов %d\n", g_pid, g_nserv);
    // Перенаправление включаем, только когда sing-box отвечает: иначе сеть пропадёт зря.
    static net::http::Response r;
    for (u64 waited = 0; waited < API_WAIT_MS; waited += 250) {
        pumpOutput();
        if (!lx::running(g_pid)) break;
        bool up = apiGet("/version", r);
        net::http::free(r);
        if (up) {
            net::tcpSetRedirect(REDIRECT_PORT);
            g_retryGap = RETRY_MIN_MS;
            setState(ST_ON, "подключаюсь...");
            klog::f("vpn: включён, трафик идёт через sing-box\n");
            g_test = true;
            return;
        }
        sched::nap(250);
    }
    stopSingBox("не ответил за 15 с");
    setState(ST_FAILED, "sing-box не поднялся, подробности: journal найти vpn");
}

// Задержки и текущий сервер из clash_api.
void poll() {
    static net::http::Response r;
    if (g_test) {
        g_test = false;
        apiGet("/group/%D0%90%D0%B2%D1%82%D0%BE/delay?url=https%3A%2F%2Fwww.gstatic.com%2Fgenerate_204&timeout=5000", r);
        net::http::free(r);
    }
    if (!apiGet("/proxies", r)) { net::http::free(r); return; }
    static clash::Proxy px[MAX_SERVERS + 4];
    int n = clash::parseProxies(reinterpret_cast<const char*>(r.body), (int)r.len, px, MAX_SERVERS + 4);
    net::http::free(r);
    if (n < 0) return;
    MutexGuard g(g_lk);
    char sel[STR] = "", autoNow[STR] = "";
    for (int i = 0; i < n; ++i) {
        if (!strcmp(px[i].name, TAG_SELECT)) strncpyz(sel, px[i].now, sizeof sel);
        if (!strcmp(px[i].name, TAG_AUTO)) strncpyz(autoNow, px[i].now, sizeof autoNow);
        for (int k = 0; k < g_nserv; ++k) if (!strcmp(g_names[k], px[i].name)) g_delay[k] = px[i].delay;
    }
    const char* now = !strcmp(sel, TAG_AUTO) ? autoNow : sel;
    if (strcmp(now, g_now)) {
        int d = -1;
        for (int k = 0; k < g_nserv; ++k) if (!strcmp(g_names[k], now)) d = g_delay[k];
        klog::f("vpn: трафик через \"%s\"%s, задержка %d мс\n", now, g_selected[0] ? " (выбран вручную)" : "", d);
    }
    strncpyz(g_now, now, sizeof g_now);
    char t[160];
    join(t, sizeof t, "подключено: ", g_now[0] ? g_now : "...");
    strncpyz(g_stateText, t, sizeof g_stateText);
    bump();
}

void applySelection() {
    g_selectPending = false;
    char sel[STR];
    { MutexGuard g(g_lk); strncpyz(sel, g_selected[0] ? g_selected : TAG_AUTO, sizeof sel); }
    char body[STR * 2 + 16];
    int k = 0;
    auto put = [&](const char* s) { while (*s && k < (int)sizeof body - 2) body[k++] = *s++; };
    put("{\"name\":\"");
    for (const char* p = sel; *p && k < (int)sizeof body - 4; ++p) { if (*p == '"' || *p == '\\') body[k++] = '\\'; body[k++] = *p; }
    put("\"}");
    body[k] = 0;
    static net::http::Response r;
    apiGet("/proxies/%D0%92%D1%8B%D0%B1%D0%BE%D1%80", r, "PUT", body);
    net::http::free(r);
}

[[noreturn]] void thread() {
    loadSubs();
    loadState();
    rebuildServers();
    u64 lastPoll = 0;
    for (;;) {
        u64 now = nowMs();
        if (g_refresh) {
            g_refresh = false;
            refreshAll();
            // Список изменился: sing-box перезапускается с новым конфигом.
            if (g_pid >= 0) { stopSingBox("новый список серверов"); g_retryAt = 0; }
        }
        bool running = g_pid >= 0 && lx::running(g_pid);
        if (g_pid >= 0 && !running) {
            pumpOutput();
            int code = lx::exitCode(g_pid);
            lx::reap(g_pid);
            g_pid = -1;
            net::tcpSetRedirect(0);
            klog::f("vpn: sing-box вышел с кодом %d, сеть напрямую, повтор через %u с\n", code, (unsigned)(g_retryGap / 1000));
            setState(ST_FAILED, "sing-box упал, перезапускаю (journal найти vpn)");
            g_retryAt = now + g_retryGap;
            g_retryGap = g_retryGap * 2 > RETRY_MAX_MS ? RETRY_MAX_MS : g_retryGap * 2;
        }
        if (g_want && g_pid < 0 && now >= g_retryAt) {
            startSingBox();
            if (g_pid < 0) { g_retryAt = nowMs() + g_retryGap; g_retryGap = g_retryGap * 2 > RETRY_MAX_MS ? RETRY_MAX_MS : g_retryGap * 2; }
        }
        if (!g_want && g_pid >= 0) { stopSingBox("выключен"); setState(ST_OFF, "выключено"); }
        if (!g_want && g_state != ST_OFF) setState(ST_OFF, "выключено");
        if (g_pid >= 0) {
            pumpOutput();
            if (g_selectPending) applySelection();
            if (g_test || now - lastPoll >= POLL_MS) { lastPoll = now; poll(); }
        }
        sched::nap((u32)TICK_MS);
    }
}
}

void start() {
    if (g_tid >= 0) return;
    g_servers = static_cast<Server*>(heap::kmalloc(sizeof(Server) * MAX_SERVERS));
    g_names = static_cast<char (*)[STR]>(heap::kmalloc((u64)STR * MAX_SERVERS));
    if (!g_servers || !g_names) { klog::f("vpn: нет памяти\n"); return; }
    g_tid = sched::create(thread, 128 * 1024);
    if (g_tid >= 0) sched::setName(g_tid, "VPN");
}

int subCount() { MutexGuard g(g_lk); return g_nsubs; }

bool subAt(int i, SubInfo& out) {
    MutexGuard g(g_lk);
    if (i < 0 || i >= g_nsubs) return false;
    out = g_subs[i].info;
    return true;
}

bool addSub(const char* url, const char* name) {
    if (!url) return false;
    while (*url == ' ') ++url;
    if (strncmp(url, "http://", 7) && strncmp(url, "https://", 8)) return false;
    {
        MutexGuard g(g_lk);
        if (g_nsubs >= MAX_SUBS) return false;
        Sub& s = g_subs[g_nsubs++];
        s = Sub{};
        s.id = g_nextId++;
        strncpyz(s.info.url, url, sizeof s.info.url);
        // Хвостовые пробелы и переводы строк из буфера обмена.
        for (int k = (int)strlen(s.info.url) - 1; k >= 0 && (s.info.url[k] == ' ' || s.info.url[k] == '\n' || s.info.url[k] == '\r'); --k) s.info.url[k] = 0;
        if (name && *name) strncpyz(s.info.name, name, sizeof s.info.name);
        else nameFromUrl(s.info.url, s.info.name, sizeof s.info.name);
        strncpyz(s.info.status, "жду скачивания", sizeof s.info.status);
        bump();
    }
    saveSubs();
    g_refresh = true;
    wake();
    return true;
}

bool removeSub(int i) {
    u32 id;
    {
        MutexGuard g(g_lk);
        if (i < 0 || i >= g_nsubs) return false;
        id = g_subs[i].id;
        for (int k = i + 1; k < g_nsubs; ++k) g_subs[k - 1] = g_subs[k];
        --g_nsubs;
        bump();
    }
    char name[32], path[160];
    cacheName(id, name, sizeof name);
    join(path, sizeof path, DIR, name);
    if (fs::Node* f = fs::resolve(path, nullptr)) fs::remove(f);
    saveSubs();
    g_refresh = true;
    wake();
    return true;
}

void refresh() { g_refresh = true; wake(); }

void setEnabled(bool on) {
    g_want = on;
    g_retryAt = 0;
    g_retryGap = RETRY_MIN_MS;
    saveState();
    { MutexGuard g(g_lk); bump(); }
    wake();
}

bool enabled() { return g_want; }
State state() { return g_state; }

const char* stateText() {
    static char copy[160];
    MutexGuard g(g_lk);
    strncpyz(copy, g_stateText, sizeof copy);
    return copy;
}

int serverCount() { MutexGuard g(g_lk); return g_nserv; }

bool serverAt(int i, char* name, int nameCap, const char** kind, int& delayMs) {
    MutexGuard g(g_lk);
    if (i < 0 || i >= g_nserv) return false;
    strncpyz(name, g_names[i], (u64)nameCap);
    if (kind) *kind = g_servers[i].proto == P_VLESS ? (g_servers[i].security == S_REALITY ? "VLESS REALITY" : "VLESS") : "Hysteria2";
    delayMs = g_delay[i];
    return true;
}

void current(char* out, int cap, bool& manual) {
    MutexGuard g(g_lk);
    strncpyz(out, g_state == ST_ON ? g_now : "", (u64)cap);
    manual = g_selected[0] != 0;
}

void select(const char* name) {
    {
        MutexGuard g(g_lk);
        strncpyz(g_selected, name ? name : "", sizeof g_selected);
        bump();
    }
    saveState();
    g_selectPending = true;
    wake();
}

void testDelays() { g_test = true; wake(); }

u64 version() { return g_ver; }
}
