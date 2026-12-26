// ЫвакОС - установка слоя Linux и программ.
//
// Каталог - текст: строка на программу, поля через табуляцию (tools/lxstore.py). Файлы
// качаются кусками, так что обрыв сети стоит одного куска, а не всей загрузки. Пишутся
// под временным именем, настоящее получают только после сверки SHA-256.
#include "store.hpp"
#include "lx.hpp"
#include "../desk/desk.hpp"
#include "../fs/linuxpack.hpp"
#include "../fs/mount.hpp"
#include "../lib/klog.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include "../net/http.hpp"
#include "../sched/sched.hpp"
#include "../ui/deflate.hpp"
#include "../ui/icons.hpp"

#include "bearssl.h"

namespace yvak::lxstore {
namespace {
constexpr const char* SITE = "https://yvak.ru/static/yvakinc/os/linux-2/";
constexpr const char* DIR = "/home/linux";
constexpr const char* CATALOG = "/home/linux/catalog.txt";
constexpr const char* ROOT_VERSION = "/home/linux/root.version";
constexpr const char* ROOT_PART = "/home/linux/root.part";
constexpr u64 PIECE = 8ull << 20, SEGMENT = 4ull << 20, READ_PIECE = 512ull << 10;
constexpr u64 SPARE = 64ull << 20;             // столько оставляю на диске свободным
constexpr int TRIES = 6, QUEUE = 16, PATH_CAP = 300;

enum Op { OP_REFRESH, OP_ROOT, OP_ROOT_FILE, OP_APP, OP_REMOVE, OP_REMOVE_ROOT };
struct Job { Op op; char arg[PATH_CAP]; };

Mutex g_lock;                                  // всё ниже
App g_app[MAX_APPS];
int g_n = 0;
Job g_queue[QUEUE];
int g_nq = 0;
Progress g_progress;
char g_error[200] = "";
char g_rootVersion[24] = "", g_rootSha[65] = "", g_rootFile[64] = "", g_rootHave[24] = "";
u64 g_rootSize = 0;
bool g_online = false, g_started = false;
volatile bool g_cancel = false;
volatile u64 g_version = 1;

void copyz(char* d, const char* s, int cap) { int i = 0; for (; s && s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void append(char* d, const char* s, int cap) { int n = (int)strlen(d); copyz(d + n, s, cap - n); }
void appendNum(char* d, u64 v, int cap) {
    char t[24]; int k = 24; t[--k] = 0;
    do { t[--k] = (char)('0' + v % 10); v /= 10; } while (v);
    append(d, t + k, cap);
}
u64 number(const char* s) { u64 v = 0; for (; *s >= '0' && *s <= '9'; ++s) v = v * 10 + (u64)(*s - '0'); return v; }
void changed() { __atomic_add_fetch(&g_version, 1, __ATOMIC_ACQ_REL); }

bool fail(const char* text) {
    MutexGuard g(g_lock);
    if (!g_cancel) copyz(g_error, text, sizeof(g_error));
    klog::f("слой Linux: %s\n", g_cancel ? "отменено" : text);
    changed();
    return false;
}

void setTotal(u64 total) { MutexGuard g(g_lock); g_progress.total = total; g_progress.done = 0; changed(); }
void addDone(u64 done) { MutexGuard g(g_lock); g_progress.done = done; changed(); }

App* rowOf(const char* id) {
    for (int i = 0; i < g_n; ++i) if (!strcmp(g_app[i].id, id)) return &g_app[i];
    return nullptr;
}

// --- файлы ---

char* readText(const char* path) {
    MutexGuard g(fs::treeLock());
    fs::Node* f = fs::lookup(path, nullptr);
    if (!f || f->isDir) return nullptr;
    u64 n = fs::sizeOf(f);
    if (n > 256 * 1024) return nullptr;
    char* t = static_cast<char*>(heap::kmalloc(n + 1));
    if (!t) return nullptr;
    if (fs::readAt(f, 0, t, n) != (i64)n) { heap::kfree(t); return nullptr; }
    t[n] = 0;
    return t;
}

void removePath(const char* path) {
    MutexGuard g(fs::treeLock());
    if (fs::Node* f = fs::lookup(path, nullptr)) fs::remove(f);
}

bool renameTo(const char* path, const char* name) {
    MutexGuard g(fs::treeLock());
    fs::Node* f = fs::lookup(path, nullptr);
    if (!f) return false;
    if (fs::Node* old = fs::find(f->parent, name)) fs::remove(old);
    return fs::rename(f, name);
}

// Значение ключа из app.ini: "ключ = значение".
bool iniValue(const char* text, const char* key, char* out, int cap) {
    int kl = (int)strlen(key);
    for (const char* s = text; *s;) {
        const char* e = s; while (*e && *e != '\n') ++e;
        if (!strncmp(s, key, (u64)kl) && !strncmp(s + kl, " = ", 3)) {
            const char* v = s + kl + 3;
            int n = (int)(e - v);
            if (n > cap - 1) n = cap - 1;
            memcpy(out, v, (u64)n); out[n] = 0;
            return true;
        }
        s = *e ? e + 1 : e;
    }
    out[0] = 0;
    return false;
}

void layerPath(const char* id, const char* file, char* out, int cap) {
    copyz(out, "/linux/apps/", cap); append(out, id, cap); append(out, file, cap);
}

void registerIcon(const char* id, const u8* png, u64 n) {
    char name[32] = "lx-";
    append(name, id, sizeof(name));
    ui::icons::addPicture(name, png, n);
}

void iconFromLayer(const char* id) {
    char path[PATH_CAP];
    layerPath(id, "/yvak/icon.png", path, sizeof(path));
    u8* data = nullptr;
    u64 n = 0;
    {
        MutexGuard g(fs::treeLock());
        fs::Node* f = fs::lookup(path, nullptr);
        n = f ? fs::sizeOf(f) : 0;
        if (n && n < (1u << 20)) data = static_cast<u8*>(heap::kmalloc(n));
        if (data && fs::readAt(f, 0, data, n) != (i64)n) { heap::kfree(data); data = nullptr; }
    }
    if (data) { registerIcon(id, data, n); heap::kfree(data); }
}

// --- что стоит ---

void noteInstalled(const char* id) {
    char path[PATH_CAP];
    layerPath(id, "/yvak/app.ini", path, sizeof(path));
    char* ini = readText(path);
    if (!ini) return;
    {
        MutexGuard g(g_lock);
        App* a = rowOf(id);
        if (!a && g_n < MAX_APPS) {            // каталога ещё нет: всё берём из самой программы
            a = &g_app[g_n++];
            *a = App{};
            copyz(a->id, id, sizeof(a->id));
            iniValue(ini, "name", a->name, sizeof(a->name));
            iniValue(ini, "kind", a->kind, sizeof(a->kind));
            iniValue(ini, "about", a->about, sizeof(a->about));
            iniValue(ini, "version", a->version, sizeof(a->version));
        }
        if (a) {
            iniValue(ini, "version", a->have, sizeof(a->have));
            char mode[8]; iniValue(ini, "mode", mode, sizeof(mode));
            a->terminal = !strcmp(mode, "term");
        }
    }
    heap::kfree(ini);
    iconFromLayer(id);
    changed();
}

void scanInstalled() {
    linuxpack::mountAll();
    { MutexGuard g(g_lock); for (int i = 0; i < g_n; ++i) g_app[i].have[0] = 0; }
    for (int i = 0; i < linuxpack::MAX_LAYERS; ++i) {
        char id[24]; copyz(id, linuxpack::layerId(i), sizeof(id));
        if (id[0]) noteInstalled(id);
    }
    char* v = readText(ROOT_VERSION);
    { MutexGuard g(g_lock); copyz(g_rootHave, v ? v : "", sizeof(g_rootHave)); }
    if (v) heap::kfree(v);
    changed();
}

// --- каталог ---

// Следующее поле строки, конец поля обнуляется.
char* field(char*& s) {
    char* b = s;
    while (*s && *s != '\t') ++s;
    if (*s) *s++ = 0;
    return b;
}

void parseCatalog(char* t) {
    MutexGuard g(g_lock);
    g_n = 0;
    while (*t) {
        char* line = t;
        while (*t && *t != '\n') ++t;
        if (*t) *t++ = 0;
        const char* what = field(line);
        if (!strcmp(what, "linux")) {
            copyz(g_rootVersion, field(line), sizeof(g_rootVersion));
            g_rootSize = number(field(line));
            copyz(g_rootSha, field(line), sizeof(g_rootSha));
            copyz(g_rootFile, field(line), sizeof(g_rootFile));
        } else if (!strcmp(what, "app") && g_n < MAX_APPS) {
            App& a = g_app[g_n];
            a = App{};
            copyz(a.id, field(line), sizeof(a.id));
            copyz(a.name, field(line), sizeof(a.name));
            copyz(a.version, field(line), sizeof(a.version));
            copyz(a.kind, field(line), sizeof(a.kind));
            a.size = number(field(line));
            copyz(a.sha, field(line), sizeof(a.sha));
            copyz(a.about, field(line), sizeof(a.about));
            // Имя идёт в путь файла: из каталога беру только простые.
            bool ok = a.id[0] != 0;
            for (const char* c = a.id; *c; ++c) if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-')) ok = false;
            if (ok) ++g_n;
        }
    }
    changed();
}

void siteUrl(const char* file, char* out, int cap) {
    copyz(out, desk::cfg("linux.store", SITE), cap);
    append(out, file, cap);
}

// Значки ждут, пока нечего ставить: на плохой сети каждый мог держать очередь по 30 с.
bool g_iconsLeft = false;
void loadIcons() {
    g_iconsLeft = false;
    for (int i = 0;; ++i) {
        App a;
        if (!at(i, a) || g_cancel) return;
        if (g_nq) { g_iconsLeft = true; return; }
        char name[32] = "lx-"; append(name, a.id, sizeof(name));
        if (ui::icons::has(name)) continue;
        char file[64] = "apps/", url[PATH_CAP];
        append(file, a.id, sizeof(file)); append(file, ".png", sizeof(file));
        siteUrl(file, url, sizeof(url));
        net::http::Response r;
        if (net::http::get(url, r) && r.status == 200 && r.body) { registerIcon(a.id, r.body, r.len); changed(); }
        net::http::free(r);
    }
}

void doRefresh() {
    static bool cached = false;
    if (!cached) {
        cached = true;
        if (char* t = readText(CATALOG)) { parseCatalog(t); heap::kfree(t); }
    }
    scanInstalled();
    char url[PATH_CAP];
    siteUrl("catalog.txt", url, sizeof(url));
    net::http::Response r;
    bool ok = net::http::get(url, r) && r.status == 200 && r.body && r.len > 6 && r.len < 256 * 1024 && !memcmp(r.body, "linux\t", 6);
    if (ok) {
        char* t = static_cast<char*>(heap::kmalloc(r.len + 1));
        if (t) {
            memcpy(t, r.body, r.len); t[r.len] = 0;
            if (mount::homeOnDisk()) { fs::mkdirs(DIR); fs::writePath(CATALOG, t, r.len); }
            parseCatalog(t);
            heap::kfree(t);
            g_online = true;
        }
    }
    net::http::free(r);
    if (ok) { scanInstalled(); g_iconsLeft = true; }
    changed();
}

// --- запись большого файла ---

// Копит куски по SEGMENT и отдаёт их exFAT мимо общего замка ФС.
struct Sink {
    fs::BigWrite big;
    char* buf = nullptr;
    u64 fill = 0, off = 0;
    bool open = false;

    bool begin(const char* path, u64 size) {
        buf = static_cast<char*>(heap::kmalloc(SEGMENT));
        if (!buf) return fail("не хватило памяти");
        fs::mkdirs(linuxpack::APPS_DIR);
        MutexGuard g(fs::treeLock());
        if (fs::Node* old = fs::lookup(path, nullptr)) fs::remove(old);
        fs::Node* f = fs::writePath(path, "", 0);
        open = f && fs::bigBegin(f, size, big);
        return open || fail("не получилось занять место на разделе данных");
    }
    bool flush() {
        if (!fill) return true;
        if (!fs::bigPart(big, off, buf, fill)) return fail("диск не принял данные");
        off += fill; fill = 0;
        return true;
    }
    bool put(const u8* d, u64 n) {
        while (n) {
            u64 k = SEGMENT - fill < n ? SEGMENT - fill : n;
            memcpy(buf + fill, d, k);
            fill += k; d += k; n -= k;
            if (fill == SEGMENT && !flush()) return false;
        }
        return true;
    }
    bool commit(const char* path) {
        if (!flush()) return false;
        MutexGuard g(fs::treeLock());
        fs::Node* f = fs::lookup(path, nullptr);
        if (!f || !fs::bigCommit(f, big)) return fail("диск не принял данные");
        open = false;
        return true;
    }
    ~Sink() { if (open) fs::bigAbort(big); if (buf) heap::kfree(buf); }
};

u32 le32(const u8* p) { return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }

// Поток байт архива или образа: из ZIP берётся первый файл, он лежит без сжатия.
struct Unwrap {
    Sink sink;
    const char* path;
    br_sha256_context sha;
    u64 skip = 0, left = 0;
    u32 crc = 0, wantCrc = 0;
    bool zip = false, started = false;

    explicit Unwrap(const char* p) : path(p) { br_sha256_init(&sha); }

    bool start(const u8* d, u64 n, u64 whole) {
        started = true;
        left = whole;
        if (n >= 30 && le32(d) == 0x04034b50) {
            u32 flags = d[6] | (u32)d[7] << 8, method = d[8] | (u32)d[9] << 8;
            skip = 30 + (d[26] | (u64)d[27] << 8) + (d[28] | (u64)d[29] << 8);
            left = le32(d + 18);
            wantCrc = le32(d + 14);
            zip = true;
            if (method || flags & 8 || left == 0xFFFFFFFF || skip + left > whole || skip + 4 > n)
                return fail("архив пересобран: нужен тот, что скачан с сайта");
        }
        if (n < skip + 4 || memcmp(d + skip, "YLX1", 4)) return fail("в этом файле нет слоя Linux");
        if (mount::homeFreeBytes() < left + SPARE) return fail("не хватает места на разделе данных");
        return sink.begin(path, left);
    }
    bool feed(const u8* d, u64 n, u64 whole) {
        br_sha256_update(&sha, d, n);
        if (!started && !start(d, n, whole)) return false;
        u64 s = skip < n ? skip : n;
        skip -= s; d += s; n -= s;
        if (n > left) n = left;
        left -= n;
        if (zip) crc = deflate::crc32(d, n, crc);
        return sink.put(d, n);
    }
    bool finish(const char* wantSha) {
        if (left) return fail("файл оборван");
        u8 h[32]; br_sha256_out(&sha, h);
        char hex[65];
        for (int i = 0; i < 32; ++i) { hex[i * 2] = "0123456789abcdef"[h[i] >> 4]; hex[i * 2 + 1] = "0123456789abcdef"[h[i] & 15]; }
        hex[64] = 0;
        if (wantSha && strcmp(hex, wantSha)) return fail("контрольная сумма не сошлась, скачайте ещё раз");
        if (zip && crc != wantCrc) return fail("архив повреждён, скачайте ещё раз");
        return sink.commit(path);
    }
};

struct Pull { u64 base; };
bool onProgress(void* ctx, u64 got, u64) {
    addDone(static_cast<Pull*>(ctx)->base + got);
    return !g_cancel;
}

bool download(const char* file, u64 size, const char* sha, const char* path) {
    char url[PATH_CAP];
    siteUrl(file, url, sizeof(url));
    setTotal(size);
    Unwrap out(path);
    for (u64 off = 0; off < size;) {
        u64 n = size - off < PIECE ? size - off : PIECE;
        char range[80] = "Range: bytes=";
        appendNum(range, off, sizeof(range)); append(range, "-", sizeof(range));
        appendNum(range, off + n - 1, sizeof(range)); append(range, "\r\n", sizeof(range));
        Pull pull{ off };
        net::http::Options o;
        o.headers = range; o.progress = onProgress; o.ctx = &pull;
        bool got = false;
        for (int t = 0; t < TRIES && !got && !g_cancel; ++t) {
            if (t) sched::nap((u32)(500 << t));
            net::http::Response r;
            got = net::http::get(url, r, o) && r.body && r.len == n && (r.status == 206 || (r.status == 200 && n == size));
            bool ok = !got || out.feed(r.body, n, size);
            net::http::free(r);
            if (!ok) return false;
        }
        if (g_cancel) return fail("отменено");
        if (!got) return fail("загрузка оборвалась, проверьте интернет и нажмите ещё раз");
        off += n;
        addDone(off);
    }
    return out.finish(sha);
}

bool copyIn(const char* from, const char* path) {
    u64 size = 0;
    {
        MutexGuard g(fs::treeLock());
        fs::Node* f = fs::lookup(from, nullptr);
        if (!f || f->isDir) return fail("файл не найден");
        size = fs::sizeOf(f);
    }
    setTotal(size);
    u8* buf = static_cast<u8*>(heap::kmalloc(READ_PIECE));
    if (!buf) return fail("не хватило памяти");
    Unwrap out(path);
    bool ok = true;
    for (u64 off = 0; ok && off < size;) {
        u64 n = size - off < READ_PIECE ? size - off : READ_PIECE;
        {
            MutexGuard g(fs::treeLock());
            fs::Node* f = fs::lookup(from, nullptr);
            ok = f && fs::readAt(f, off, buf, n) == (i64)n;
        }
        if (!ok) { fail("файл не читается: флешку вынули?"); break; }
        if (g_cancel) { ok = fail("отменено"); break; }
        ok = out.feed(buf, n, size);
        off += n;
        addDone(off);
    }
    heap::kfree(buf);
    return ok && out.finish(nullptr);
}

// --- действия ---

bool needDisk() {
    return mount::homeOnDisk() ||
           fail("некуда ставить: система запущена без раздела данных. Поставьте ЫвакОС на диск или флешку через Ыустановку");
}

void doRoot(const char* file) {
    if (!needDisk()) return;
    char ver[24], sha[65], name[64]; u64 size;
    { MutexGuard g(g_lock); copyz(ver, g_rootVersion, 24); copyz(sha, g_rootSha, 65); copyz(name, g_rootFile, 64); size = g_rootSize; }
    if (lx::programs() && linuxpack::rootMounted()) { fail("закройте программы Linux, браузер и VPN: они работают на старом слое"); return; }
    if (!file && !size) { fail("каталог не загрузился, проверьте интернет"); return; }
    if (!(file ? copyIn(file, ROOT_PART) : download(name, size, sha, ROOT_PART))) { removePath(ROOT_PART); return; }
    linuxpack::unmountRoot();
    if (!renameTo(ROOT_PART, "root.ylx") || !linuxpack::mountRoot()) { fail("слой записан, но не открылся"); return; }
    // У архива из файла версии нет: считаю его свежим, пока каталог не скажет другого.
    if (!ver[0]) copyz(ver, "1", sizeof(ver));
    fs::writePath(ROOT_VERSION, ver, strlen(ver));
    scanInstalled();
    desk::notify("Слой Linux установлен", "Дальше он включается сам при каждом запуске", "app-terminal", desk::N_OK);
}

void appFile(const char* id, const char* ext, char* out, int cap) {
    copyz(out, linuxpack::APPS_DIR, cap); append(out, "/", cap); append(out, id, cap); append(out, ext, cap);
}

void doInstall(const char* id) {
    App a;
    if (!needDisk() || !find(id, a)) return;
    if (!linuxpack::rootMounted()) { fail("сначала поставьте слой Linux"); return; }
    char layer[64] = "/linux/apps/";
    append(layer, id, sizeof(layer));
    if (lx::layerBusy(linuxpack::layerMask(layer))) { fail("программа открыта: закройте её и повторите"); return; }
    char part[PATH_CAP], file[64] = "apps/", name[40];
    appFile(id, ".part", part, sizeof(part));
    append(file, id, sizeof(file)); append(file, ".ylx", sizeof(file));
    copyz(name, id, sizeof(name)); append(name, ".ylx", sizeof(name));
    if (!download(file, a.size, a.sha, part)) { removePath(part); return; }
    linuxpack::unmountLayer(id);
    if (!renameTo(part, name) || !linuxpack::mountLayer(id)) { fail("программа записана, но не открылась"); return; }
    noteInstalled(id);
    desk::notify(a.name, "Установлена, ищите её в Пуске", "app-program", desk::N_OK);
}

void doRemove(const char* id) {
    char p[64] = "/linux/apps/", file[PATH_CAP];
    append(p, id, sizeof(p));
    if (lx::layerBusy(linuxpack::layerMask(p))) { fail("программа открыта: закройте её и повторите"); return; }
    linuxpack::unmountLayer(id);
    appFile(id, ".ylx", file, sizeof(file));
    removePath(file);
    MutexGuard g(g_lock);
    if (App* a = rowOf(id)) a->have[0] = 0;
    changed();
}

void doRemoveRoot() {
    if (linuxpack::rootBuiltIn()) { fail("этот слой пришёл вместе с системой, удалять нечего"); return; }
    if (lx::programs()) { fail("закройте программы Linux, браузер и VPN и повторите"); return; }
    linuxpack::unmountRoot();
    removePath(linuxpack::ROOT_FILE);
    removePath(ROOT_VERSION);
    linuxpack::mountRoot();                  // под ним мог лежать слой с раздела EFI
    scanInstalled();
}

void run(const Job& j) {
    switch (j.op) {
    case OP_REFRESH:     doRefresh(); break;
    case OP_ROOT:        doRoot(nullptr); break;
    case OP_ROOT_FILE:   doRoot(j.arg); break;
    case OP_APP:         doInstall(j.arg); break;
    case OP_REMOVE:      doRemove(j.arg); break;
    case OP_REMOVE_ROOT: doRemoveRoot(); break;
    }
}

What whatOf(Op op) {
    return op == OP_REFRESH ? W_CATALOG : op == OP_ROOT || op == OP_ROOT_FILE ? W_ROOT : op == OP_APP ? W_APP : W_REMOVE;
}

[[noreturn]] void worker() {
    for (;;) {
        Job j{};
        bool have = false;
        {
            MutexGuard g(g_lock);
            if (g_nq) {
                j = g_queue[0];
                for (int i = 1; i < g_nq; ++i) g_queue[i - 1] = g_queue[i];
                --g_nq;
                have = true;
                g_cancel = false;
                g_progress = Progress{};
                g_progress.what = whatOf(j.op);
                if (j.op == OP_APP || j.op == OP_REMOVE) copyz(g_progress.id, j.arg, sizeof(g_progress.id));
            }
        }
        if (!have) { if (g_iconsLeft) loadIcons(); else sched::nap(100); continue; }
        changed();
        run(j);
        { MutexGuard g(g_lock); g_progress = Progress{}; }
        changed();
    }
}

void enqueue(Op op, const char* arg) {
    {
        MutexGuard g(g_lock);
        if (g_nq >= QUEUE) return;
        for (int i = 0; i < g_nq; ++i) if (g_queue[i].op == op && !strcmp(g_queue[i].arg, arg)) return;
        g_queue[g_nq].op = op;
        copyz(g_queue[g_nq++].arg, arg, PATH_CAP);
        if (op != OP_REFRESH) g_error[0] = 0;
        if (!g_started) {
            int t = sched::create(worker, 128 * 1024);
            g_started = t >= 0;
            if (g_started) sched::setName(t, "программы Linux");
        }
    }
    changed();
}
}

void refresh() { enqueue(OP_REFRESH, ""); }
void installRoot() { enqueue(OP_ROOT, ""); }
void installRootFrom(const char* path) { enqueue(OP_ROOT_FILE, path); }
void install(const char* id) { enqueue(OP_APP, id); }
void remove(const char* id) { enqueue(OP_REMOVE, id); }
void removeRoot() { enqueue(OP_REMOVE_ROOT, ""); }
void cancel() { g_cancel = true; }

int count() { return g_n; }
bool at(int i, App& out) { MutexGuard g(g_lock); if (i < 0 || i >= g_n) return false; out = g_app[i]; return true; }
bool find(const char* id, App& out) { MutexGuard g(g_lock); App* a = rowOf(id); if (a) out = *a; return a != nullptr; }
Progress progress() { MutexGuard g(g_lock); return g_progress; }

bool queued(const char* id) {
    MutexGuard g(g_lock);
    for (int i = 0; i < g_nq; ++i) {
        const Job& j = g_queue[i];
        if (*id ? (j.op == OP_APP || j.op == OP_REMOVE) && !strcmp(j.arg, id) : j.op == OP_ROOT || j.op == OP_ROOT_FILE) return true;
    }
    return false;
}

const char* lastError() { return g_error; }
void clearError() { MutexGuard g(g_lock); g_error[0] = 0; changed(); }
bool catalogOnline() { return g_online; }
u64 rootDownload() { return g_rootSize; }

u64 rootBytes() {
    MutexGuard g(fs::treeLock());
    fs::Node* f = linuxpack::rootBuiltIn() ? nullptr : fs::lookup(linuxpack::ROOT_FILE, nullptr);
    return f ? fs::sizeOf(f) : 0;
}

bool rootOutdated() {
    MutexGuard g(g_lock);
    return g_online && g_rootHave[0] && number(g_rootVersion) > number(g_rootHave);
}

u64 version() { return g_version; }

bool launchInfo(const char* id, LaunchInfo& out) {
    char path[PATH_CAP], mode[8];
    layerPath(id, "/yvak/app.ini", path, sizeof(path));
    char* ini = readText(path);
    if (!ini) return false;
    iniValue(ini, "name", out.name, sizeof(out.name));
    iniValue(ini, "run", out.run, sizeof(out.run));
    iniValue(ini, "env", out.env, sizeof(out.env));
    iniValue(ini, "mode", mode, sizeof(mode));
    heap::kfree(ini);
    out.terminal = !strcmp(mode, "term");
    copyz(out.icon, "lx-", sizeof(out.icon)); append(out.icon, id, sizeof(out.icon));
    if (!ui::icons::has(out.icon)) iconFromLayer(id);
    if (!ui::icons::has(out.icon)) copyz(out.icon, "app-terminal", sizeof(out.icon));
    return out.run[0] != 0;
}
}
