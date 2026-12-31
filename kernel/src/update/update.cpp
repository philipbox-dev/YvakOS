// ЫвакОС - обновление системы (см. update.hpp). Порядок записи описан в list.hpp.
#include "update.hpp"
#include "../profile.hpp"
#include "list.hpp"
#include "sign.hpp"
#include "../desk/desk.hpp"
#include "../drivers/blk.hpp"
#include "../fs/mount.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/klog.hpp"
#include "../lib/mutex.hpp"
#include "../lib/new.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include "../net/http.hpp"
#include "../net/net.hpp"
#include "../sched/sched.hpp"
#include "../version.hpp"
#include "bearssl.h"

namespace yvak::update {
namespace {
constexpr const char* SITE = "https://yvak.ru/yvakos/update";
constexpr const char* FRESH_IDX = "boot/oboi.idx";
constexpr const char* CONFS[] = { "limine.conf", "EFI/BOOT/limine.conf", "boot/limine/limine.conf" };
constexpr u64 TEXT_CAP = 256 * 1024;                     // список, настройка, оглавление
constexpr u64 WINDOW = 4ull << 20, GAP = 256ull << 10;
constexpr u64 SPARE = 8ull << 20;
constexpr u64 IN_MEMORY = 64ull << 20;                   // такие файлы качаю в память, потом пишу
constexpr int TRIES = 4;
constexpr u32 FIRST_CHECK_MS = 60 * 1000, TICK_MS = 250, DAY_S = 24 * 3600;
constexpr u64 LIST_BLOCK = 2048;

constexpr const char* NOT_HERE = "Система запущена с диска, на который нельзя писать. Поставьте её на диск или флешку прошивальщиком.";

enum Job : u8 { J_NONE, J_CHECK, J_FILE, J_INSTALL };

char g_listPath[64] = "os/files.txt", g_idxPath[64] = "boot/oboi.idx";
Mutex g_lock;                                            // g_st и g_file
Status g_st;
char g_file[512] = "";                                   // пусто - ставим с сайта
volatile Job g_job = J_NONE;
volatile bool g_cancel = false;
bool g_quiet = false;                                    // проверка по расписанию: молчим об ошибках
List* g_next = nullptr;                                  // трогает только рабочий поток
List* g_cur = nullptr;
u64 g_curBuild = 0;
bool g_curRead = false;

void copyz(char* d, const char* s, u64 cap) { u64 i = 0; for (; s[i] && i + 1 < cap; ++i) d[i] = s[i]; d[i] = 0; }
void append(char* d, const char* s, u64 cap) { u64 n = strlen(d); if (n < cap) copyz(d + n, s, cap - n); }
void appendNum(char* d, u64 v, u64 cap) {
    char t[24]; int k = 23; t[23] = 0;
    do { t[--k] = (char)('0' + v % 10); v /= 10; } while (v);
    append(d, t + k, cap);
}

struct Buf {
    char* p;
    explicit Buf(u64 n) : p(static_cast<char*>(heap::kmalloc(n))) {}
    ~Buf() { if (p) heap::kfree(p); }
};

bool fail(const char* why) {
    MutexGuard g(g_lock);
    g_st.phase = P_FAILED;
    copyz(g_st.error, why, sizeof(g_st.error));
    klog::f("обновление: %s\n", why);
    return false;
}
void stage(const char* s) { MutexGuard g(g_lock); g_st.stage = s; }
void phase(Phase p) { MutexGuard g(g_lock); g_st.phase = p; }

bool readList(const char* path, List& out) {
    Buf b(TEXT_CAP);
    if (!b.p) return false;
    int n = mount::readBootEsp(path, b.p, (int)TEXT_CAP);
    return n > 0 && parse(b.p, (u64)n, out);
}
void loadCurrent() {
    if (g_curRead) return;
    if (!g_cur) g_cur = new (heap::kmalloc(sizeof(List))) List();
    if (!g_next) g_next = new (heap::kmalloc(sizeof(List))) List();
    if (!readList(g_listPath, *g_cur)) { g_cur->n = 0; g_cur->build = 0; klog::f("обновление: списка %s нет\n", g_listPath); }
    g_curBuild = g_cur->build;
    g_curRead = true;
}
const char* edition() { return g_cur && g_cur->build ? g_cur->edition : profile::info().key; }

// ---- откуда брать байты ----
bool readFile(const char* path, u64 off, void* buf, u64 n) {
    MutexGuard g(fs::treeLock());
    fs::Node* f = fs::lookup(path, nullptr);
    return f && !f->isDir && fs::readAt(f, off, buf, n) == (i64)n;
}
u64 fileSize(const char* path) {
    MutexGuard g(fs::treeLock());
    fs::Node* f = fs::lookup(path, nullptr);
    return f && !f->isDir ? fs::sizeOf(f) : 0;
}

struct Source {
    char file[512] = "";
    u8* win = nullptr;
    u64 at = 0, have = 0;
    ~Source() { if (win) heap::kfree(win); }

    // Докуда тянуть подряд: соседние нужные файлы одним запросом, чужое не качаем.
    u64 runEnd(u64 off) const {
        u64 end = off;
        for (bool grew = true; grew;) {
            grew = false;
            for (int i = 0; i < g_next->n; ++i) {
                const Item& it = g_next->f[i];
                bool need = (it.kind == K_FILE && !it.have) || it.kind == K_CONF || it.kind == K_IDX;
                if (need && it.off <= end + GAP && it.off + it.size > end) { end = it.off + it.size; grew = true; }
            }
        }
        return end;
    }
    bool fill(u64 off) {
        if (!win && !(win = static_cast<u8*>(heap::kmalloc(WINDOW)))) return fail("не хватило памяти");
        u64 n = runEnd(off) - off;
        if (n > WINDOW) n = WINDOW;
        if (!n) return fail("список файлов не сходится с образом");
        have = 0;
        if (file[0]) {
            if (!readFile(file, off, win, n)) return fail("файл не читается: флешку вынули?");
        } else {
            char range[80] = "Range: bytes=";
            appendNum(range, off, sizeof(range)); append(range, "-", sizeof(range));
            appendNum(range, off + n - 1, sizeof(range)); append(range, "\r\n", sizeof(range));
            net::http::Options o;
            o.headers = range;
            bool got = false;
            for (int t = 0; t < TRIES && !got && !g_cancel; ++t) {
                if (t) sched::nap((u32)(500 << t));
                net::http::Response r;
                got = net::http::get(g_next->url, r, o) && r.status == 206 && r.body && r.len == n;
                if (got) memcpy(win, r.body, n);
                net::http::free(r);
            }
            if (g_cancel) return fail("отменено");
            if (!got) return fail("загрузка оборвалась, проверьте интернет и нажмите ещё раз");
        }
        at = off; have = n;
        return true;
    }
    bool read(u64 off, void* out, u64 n) {
        for (u8* d = static_cast<u8*>(out); n;) {
            if (g_cancel) return fail("отменено");
            if (off < at || off >= at + have) { if (!fill(off)) return false; }
            u64 k = at + have - off;
            if (k > n) k = n;
            memcpy(d, win + (off - at), k);
            d += k; off += k; n -= k;
        }
        return true;
    }
};

struct Copy { Source* src; const Item* it; br_sha256_context sha; };
bool copyChunk(void* ctx, u64 off, void* buf, u64 n) {
    Copy* c = static_cast<Copy*>(ctx);
    if (!c->src->read(c->it->off + off, buf, n)) return false;
    br_sha256_update(&c->sha, buf, n);
    MutexGuard g(g_lock);
    g_st.done += n;
    return true;
}
bool hashChunk(void* ctx, const u8* d, u64 n) { br_sha256_update(static_cast<br_sha256_context*>(ctx), d, n); return true; }
bool sameSha(br_sha256_context& s, const Item& it) { u8 h[32]; br_sha256_out(&s, h); return !memcmp(h, it.sha, 32); }

struct Mem { const char* p; };
bool memChunk(void* ctx, u64 off, void* buf, u64 n) { memcpy(buf, static_cast<Mem*>(ctx)->p + off, n); return true; }

bool onDisk(const Item& it) {
    br_sha256_context s;
    br_sha256_init(&s);
    return mount::espRead(it.path, hashChunk, &s) && sameSha(s, it);
}
bool putFile(Source& src, const Item& it) {
    // Прошлая попытка оборвалась: что успело приехать, второй раз не качаю.
    if (onDisk(it)) { MutexGuard g(g_lock); g_st.done += it.size; return true; }
    Copy c{ &src, &it, {} };
    br_sha256_init(&c.sha);
    bool good = false, wrote = false;
    // Запись держит раздел EFI занятым, поэтому сначала сеть, потом диск. Огромное
    // (модель Разума) в память не влезет, оно идёт потоком.
    Buf all(it.size <= IN_MEMORY ? it.size + 1 : 1);
    if (it.size <= IN_MEMORY) {
        if (!all.p) return fail("не хватило памяти");
        for (u64 off = 0; off < it.size;) {
            u64 n = it.size - off < (1u << 20) ? it.size - off : 1u << 20;
            if (!copyChunk(&c, off, all.p + off, n)) return false;
            off += n;
        }
        good = sameSha(c.sha, it);
        Mem m{ all.p };
        wrote = good && mount::espWrite(it.path, it.size, memChunk, &m);
    } else {
        wrote = mount::espWrite(it.path, it.size, copyChunk, &c);
        good = wrote && sameSha(c.sha, it);
        if (!wrote && status().phase == P_FAILED) return false;
        if (!wrote) good = true;
    }
    if (good && !wrote) return fail("не записалось на системный раздел");
    // Прочитать обратно с диска: старая флешка врёт молча.
    if (good && onDisk(it)) return true;
    mount::espRemove(it.path);
    return fail(good ? "диск вернул не то, что записали: он сбоит" : "контрольная сумма не сошлась, скачайте ещё раз");
}

bool putText(const char* path, const char* text, u64 len) { Mem m{ text }; return mount::espWrite(path, len, memChunk, &m); }

bool takeText(Source& src, const Item* it, char* out) {
    if (!it || it->size >= TEXT_CAP) return fail("в обновлении нет настройки загрузчика");
    if (!src.read(it->off, out, it->size)) return false;
    br_sha256_context s;
    br_sha256_init(&s);
    br_sha256_update(&s, out, it->size);
    out[it->size] = 0;
    return sameSha(s, *it) || fail("контрольная сумма не сошлась, скачайте ещё раз");
}

// Какую из трёх копий читает загрузчик, зависит от прошивки: пишем все, что есть.
bool writeConfs(const char* text, u64 len) {
    int wrote = 0;
    for (const char* c : CONFS) if (mount::rewriteBootEsp(c, text, len)) ++wrote;
    return wrote > 0;
}

// ---- уборка: на разделе остаются файлы двух версий из меню загрузчика ----
struct Keep {
    List* lists[2] = {};
    char path[2][64] = {}, idx[2][64] = {};
    int n = 0;
    bool fresh = false, coming = false;
    bool has(const char* p) const {
        for (int i = 0; i < n; ++i) {
            if (!strcmp(p, path[i]) || !strcmp(p, idx[i])) return true;
            for (int k = 0; k < lists[i]->n; ++k) if (!strcmp(lists[i]->f[k].path, p)) return true;
        }
        for (int k = 0; coming && k < g_next->n; ++k) if (!strcmp(g_next->f[k].path, p)) return true;
        return false;
    }
    ~Keep() { for (List* l : lists) if (l) heap::kfree(l); }
};
struct Trash { const Keep* keep; const char* dir; char (*names)[NAME_CAP]; int n, cap; };
bool collect(void* ctx, const vol::Entry& e) {
    Trash* t = static_cast<Trash*>(ctx);
    char p[NAME_CAP];
    if (e.dir || strlen(t->dir) + strlen(e.name) + 2 > sizeof(p)) return true;
    copyz(p, t->dir, sizeof(p)); append(p, "/", sizeof(p)); append(p, e.name, sizeof(p));
    if (!t->keep->has(p) && t->n < t->cap) copyz(t->names[t->n++], p, NAME_CAP);
    return true;
}
// entries - сколько пунктов меню беречь: 1, когда места нет и прошлой версией приходится жертвовать.
void sweep(const char* conf, int entries, bool coming) {
    Keep k;
    k.coming = coming;                                   // начатое обновление продолжится, а не начнётся заново
    int from = 0, title = -1;
    for (int i = 0; conf[i];) {                          // cmdline каждого пункта говорит, где его список
        int e = i; while (conf[e] && conf[e] != '\n') ++e;
        if (conf[i] == '/') ++title;
        from = i; while (conf[from] == ' ') ++from;
        if (title >= 0 && title < entries && k.n < 2 && !strncmp(conf + from, "cmdline:", 8)) {
            char line[512];
            int n = e - from - 8; if (n > 511) n = 511;
            memcpy(line, conf + from + 8, (u64)n); line[n] = 0;
            List* l = static_cast<List*>(heap::kmalloc(sizeof(List)));
            if (!l) return;
            new (l) List();
            k.lists[k.n] = l;
            if (!word(line, "files", k.path[k.n], 64)) copyz(k.path[k.n], FRESH_LIST, 64);
            if (!word(line, "idx", k.idx[k.n], 64)) copyz(k.idx[k.n], FRESH_IDX, 64);
            // Список не прочитался - не знаем, что его: не удаляем ничего.
            if (!readList(k.path[k.n], *l)) { ++k.n; klog::f("обновление: уборку пропустил\n"); return; }
            if (!strcmp(k.path[k.n], FRESH_LIST)) k.fresh = true;
            ++k.n;
        }
        i = conf[e] ? e + 1 : e;
    }
    if (!k.n) return;
    Trash t{ &k, "os", static_cast<char(*)[NAME_CAP]>(heap::kmalloc(MAX_FILES * NAME_CAP)), 0, MAX_FILES };
    if (!t.names) return;
    mount::espList("os", collect, &t);
    if (!k.fresh) { t.dir = "boot"; mount::espList("boot", collect, &t); }
    for (int i = 0; i < t.n; ++i) mount::espRemove(t.names[i]);
    if (t.n) klog::f("обновление: убрал старых файлов %d\n", t.n);
    heap::kfree(t.names);
}

// ---- шаги ----
void say(const char* event, u64 build) {                 // только номер сборки и что случилось
    if (!net::online()) return;
    char url[320];
    copyz(url, desk::cfg("update.site", SITE), sizeof(url));
    append(url, "?from=system&edition=", sizeof(url)); append(url, edition(), sizeof(url));
    append(url, "&have=", sizeof(url)); appendNum(url, build, sizeof(url));
    append(url, "&v=" YVAK_VERSION "&event=", sizeof(url)); append(url, event, sizeof(url));
    net::http::Response r;
    net::http::get(url, r);
    net::http::free(r);
}

void found(bool fromFile, bool trusted) {
    u64 need = plan(*g_next, g_curBuild ? g_cur : nullptr);
    MutexGuard g(g_lock);
    copyz(g_st.version, g_next->version, sizeof(g_st.version));
    copyz(g_st.news, g_next->news, sizeof(g_st.news));
    copyz(g_st.edition, g_next->edition, sizeof(g_st.edition));
    g_st.otherEdition = strcmp(g_next->edition, edition()) != 0;
    g_st.build = g_next->build; g_st.need = need; g_st.fromFile = fromFile;
    g_st.trusted = trusted;
    g_st.phase = P_FOUND;
    klog::f("обновление: есть %s, сборка %llu, качать %llu КБ\n", g_next->version, (unsigned long long)g_next->build, (unsigned long long)(need >> 10));
}

void doCheck() {
    loadCurrent();
    if (!net::online()) { if (g_quiet) phase(P_IDLE); else fail("нет интернета"); return; }
    char url[320];
    copyz(url, desk::cfg("update.site", SITE), sizeof(url));
    append(url, "?from=system&edition=", sizeof(url)); append(url, edition(), sizeof(url));
    append(url, "&have=", sizeof(url)); appendNum(url, g_curBuild, sizeof(url));
    append(url, "&v=" YVAK_VERSION, sizeof(url));
    net::http::Response r;
    bool ok = net::http::get(url, r) && r.status == 200 && r.body && parse(reinterpret_cast<const char*>(r.body), r.len, *g_next) &&
              g_next->url[0] && !strcmp(g_next->edition, edition());
    bool trusted = ok && signedBy(reinterpret_cast<const char*>(r.body), r.len, RELEASE_KEY);
    net::http::free(r);
    if (!ok) { if (g_quiet) phase(P_IDLE); else fail("сайт не ответил, попробуйте позже"); return; }
    if (g_next->build <= g_curBuild) { phase(P_LATEST); return; }
    if (!trusted) { fail("у обновления на сайте нет подписи Ывак Inc., ставить его нельзя"); return; }
    { MutexGuard g(g_lock); g_file[0] = 0; }
    found(false, true);
}

void doFile() {
    loadCurrent();
    char path[512];
    { MutexGuard g(g_lock); copyz(path, g_file, sizeof(path)); }
    u64 size = fileSize(path), at, n;
    u8 tail[24];
    if (size < 2 * LIST_BLOCK || !readFile(path, size - LIST_BLOCK, tail, sizeof(tail)) || memcmp(tail, "YVAKUPD1", 8)) {
        fail("это не образ ЫвакОС, или он старше 2.0.5 и обновляться из него нельзя"); return;
    }
    memcpy(&at, tail + 8, 8); memcpy(&n, tail + 16, 8);
    Buf b(TEXT_CAP);
    if (!b.p) { fail("не хватило памяти"); return; }
    if (!n || n > TEXT_CAP || at > size - LIST_BLOCK || n > size - LIST_BLOCK - at || !readFile(path, at, b.p, n) || !parse(b.p, n, *g_next)) {
        fail("образ повреждён, скачайте его ещё раз"); return;
    }
    if (g_next->build == g_curBuild) { fail("в этом файле та же версия, что уже стоит"); return; }
    found(true, signedBy(b.p, n, RELEASE_KEY));
}

bool doInstall() {
    phase(P_WORKING);
    if (const char* why = refuse()) return fail(why);
    Source src;
    { MutexGuard g(g_lock); copyz(src.file, g_file, sizeof(src.file)); g_st.done = 0; g_st.total = g_st.need; g_st.error[0] = 0; }
    Buf oldConf(TEXT_CAP), conf(TEXT_CAP), out(TEXT_CAP);
    if (!oldConf.p || !conf.p || !out.p) return fail("не хватило памяти");
    int oldLen = mount::readBootEsp(CONFS[0], oldConf.p, (int)TEXT_CAP);
    if (oldLen <= 0) return fail("не нашлась настройка загрузчика");

    stage("Проверяю место");
    u64 need = plan(*g_next, g_curBuild ? g_cur : nullptr);
    // Запущена "прошлая версия" из меню: рядом с новой должна остаться именно она.
    if (runsSecond(oldConf.p, (u64)oldLen, g_listPath)) {
        i64 k = renderSwap(oldConf.p, (u64)oldLen, out.p, TEXT_CAP);
        if (k < 0) return fail("не разобралась настройка загрузчика");
        memcpy(oldConf.p, out.p, (u64)k + 1); oldLen = (int)k;
    }
    sweep(oldConf.p, 2, true);
    u64 left = need;
    for (int i = 0; i < g_next->n; ++i) {
        const Item& it = g_next->f[i];
        if (it.kind == K_FILE && !it.have && onDisk(it)) left -= it.size;
    }
    if (mount::espFreeBytes() < left + SPARE && hasPrevious(oldConf.p, (u64)oldLen)) {
        i64 k = renderSingle(oldConf.p, (u64)oldLen, out.p, TEXT_CAP);
        if (k < 0 || !writeConfs(out.p, (u64)k)) return fail("не записалась настройка загрузчика");
        memcpy(oldConf.p, out.p, (u64)k + 1); oldLen = (int)k;
        sweep(oldConf.p, 1, true);
    }
    if (mount::espFreeBytes() < left + SPARE) return fail("на системном разделе не хватает места");

    stage(src.file[0] ? "Копирую новые файлы" : "Скачиваю новые файлы");
    // По порядку в образе: тогда соседние файлы приходят одним запросом.
    for (u64 last = 0, first = 1; ; first = 0) {
        const Item* pick = nullptr;
        for (int i = 0; i < g_next->n; ++i) {
            const Item& it = g_next->f[i];
            if (it.kind == K_FILE && !it.have && (first || it.off > last) && (!pick || it.off < pick->off)) pick = &it;
        }
        if (!pick) break;
        if (!putFile(src, *pick)) return false;
        last = pick->off;
    }

    stage("Готовлю загрузку");
    const Item *ci = nullptr, *ii = nullptr;
    ci = first(*g_next, K_CONF); ii = first(*g_next, K_IDX);
    char path[64];
    if (!takeText(src, ii, conf.p)) return false;
    i64 n = renderIdx(*g_next, conf.p, ii->size, out.p, TEXT_CAP);
    copyz(path, "os/", sizeof(path)); appendNum(path, g_next->build, sizeof(path)); append(path, ".idx", sizeof(path));
    if (n < 0 || !putText(path, out.p, (u64)n)) return fail("не записалось оглавление обоев");
    n = renderList(*g_next, out.p, TEXT_CAP);
    copyz(path, "os/", sizeof(path)); appendNum(path, g_next->build, sizeof(path)); append(path, ".txt", sizeof(path));
    if (n < 0 || !putText(path, out.p, (u64)n)) return fail("не записался список файлов");
    if (!takeText(src, ci, conf.p)) return false;
    n = renderConf(*g_next, conf.p, ci->size, oldConf.p, (u64)oldLen, g_curBuild ? g_cur : nullptr, out.p, TEXT_CAP);
    if (n < 0) return fail("настройка загрузчика не собралась, система не тронута");
    // Отсюда система новая. Каждая копия настройки меняется целиком, и обе версии на месте,
    // поэтому выключенный свет между записями ничего не ломает.
    if (!writeConfs(out.p, (u64)n)) return fail("не записалась настройка загрузчика");
    char num[24] = "";
    appendNum(num, g_next->build, sizeof(num));
    desk::setCfg("update.to", num);
    klog::f("обновление: готово, %s\n", g_next->version);
    phase(P_READY);
    return true;
}

// Новая система загрузилась: меню больше не ждёт, на сайт уходит "получилось".
void confirmBoot() {
    char want[24], now[24] = "";
    copyz(want, desk::cfg("update.to", ""), sizeof(want));
    Buf conf(TEXT_CAP), out(TEXT_CAP);
    int n = conf.p && out.p ? mount::readBootEsp(CONFS[0], conf.p, (int)TEXT_CAP) : -1;
    if (n > 0 && !strncmp(conf.p, "# ЫвакОС:", strlen("# ЫвакОС:"))) {
        i64 k = renderTimeout(conf.p, (u64)n, 0, out.p, TEXT_CAP);
        if (k > 0 && (k != n || memcmp(conf.p, out.p, (u64)n)))
            writeConfs(out.p, (u64)k);
    }
    if (!want[0]) return;
    if (n > 0) sweep(conf.p, 2, false);
    desk::setCfg("update.to", "");
    appendNum(now, g_curBuild, sizeof(now));
    bool good = !strcmp(want, now);
    if (good) desk::notify("Обновление", "Система обновлена до " YVAK_VERSION ". Прошлая версия осталась на диске, вернуться можно в окне \"Обновление\".", "circle-check", desk::N_OK);
    else desk::notify("Обновление", "Загрузилась прошлая версия системы.", "info");
    for (int i = 0; i < 60 && !net::online(); ++i) sched::nap(1000);
    say(good ? "done" : "back", g_curBuild);
}

[[noreturn]] void worker() {
    loadCurrent();
    confirmBoot();
    u64 waited = 0, nextAuto = FIRST_CHECK_MS;
    for (;;) {
        Job j = g_job;
        if (j == J_NONE) {
            sched::nap(TICK_MS);
            waited += TICK_MS;
            if (waited < nextAuto) continue;
            nextAuto = waited + DAY_S * 1000ull;
            Phase p = status().phase;
            if (!automatic() || refuse() || p == P_FOUND || p == P_READY) continue;
            g_quiet = true;
            phase(P_CHECKING);
            doCheck();
            g_quiet = false;
            if (status().phase == P_FOUND) {
                char t[160] = "Вышла ЫвакОС ";
                append(t, g_next->version, sizeof(t));
                append(t, ". Поставить можно прямо отсюда, файлы и настройки останутся.", sizeof(t));
                desk::notifyAction("Обновление", t, "download", desk::N_INFO, "Посмотреть", []() { desk::launch("update"); });
            }
            continue;
        }
        g_cancel = false;
        if (j == J_CHECK) doCheck();
        else if (j == J_FILE) doFile();
        else if (doInstall()) {
            if (!g_file[0]) say("ready", g_next->build);
        }
        g_job = J_NONE;
    }
}

bool ask(Job j, Phase p) {
    start();                                             // после мастера первого запуска входа ещё не было
    MutexGuard g(g_lock);
    if (g_job != J_NONE || g_st.phase == P_WORKING || g_st.phase == P_READY) return false;
    g_st.phase = p;
    g_st.error[0] = 0;
    if (j != J_INSTALL) g_st.build = 0;
    g_job = j;
    return true;
}
}

void init(const char* cmdline) {
    word(cmdline, "files", g_listPath, sizeof(g_listPath));
    word(cmdline, "idx", g_idxPath, sizeof(g_idxPath));
}
const char* idxPath() { return g_idxPath; }

void start() {
    static bool started = false;
    if (started) return;
    int t = sched::create(worker, 64 * 1024);
    if (t < 0) { klog::f("обновление: нет потока\n"); return; }
    started = true;
    sched::setName(t, "обновление");
}

const char* refuse() {
    if (!profile::appAllowed("update")) return "обновления выключил администратор";
    if (!blk::systemDevSure()) return NOT_HERE;
    static int able = -1;
    if (able < 0) {
        char b[4];
        able = mount::espRead(CONFS[0], [](void*, const u8*, u64) { return true; }, b) ? 1 : 0;
    }
    return able ? nullptr : NOT_HERE;
}

bool isImage(const char* path) {
    u64 size = fileSize(path);
    char m[8];
    return size > LIST_BLOCK && readFile(path, size - LIST_BLOCK, m, 8) && !memcmp(m, "YVAKUPD1", 8);
}
void check() { ask(J_CHECK, P_CHECKING); }
void checkFile(const char* iso) {
    { MutexGuard g(g_lock); if (g_job != J_NONE) return; copyz(g_file, iso, sizeof(g_file)); }
    ask(J_FILE, P_CHECKING);
}
void install() { Status s = status(); if (s.phase == P_FOUND || (s.phase == P_FAILED && s.build)) ask(J_INSTALL, P_WORKING); }
void cancel() { g_cancel = true; }

bool canRollback() {
    Buf conf(TEXT_CAP);
    int n = conf.p ? mount::readBootEsp(CONFS[0], conf.p, (int)TEXT_CAP) : -1;
    return n > 0 && hasPrevious(conf.p, (u64)n);
}
bool rollback() {
    if (g_job != J_NONE) return false;
    Buf conf(TEXT_CAP), out(TEXT_CAP);
    int n = conf.p && out.p ? mount::readBootEsp(CONFS[0], conf.p, (int)TEXT_CAP) : -1;
    i64 k = n > 0 ? renderSwap(conf.p, (u64)n, out.p, TEXT_CAP) : -1;
    if (k < 0) return false;
    return writeConfs(out.p, (u64)k);
}

Status status() { MutexGuard g(g_lock); return g_st; }
u64 currentBuild() { return g_curBuild; }
bool automatic() { return desk::cfgInt("update.auto", 1) != 0; }
void setAutomatic(bool on) { desk::setCfgInt("update.auto", on); }
}
