// ЫвакОС - резервные копии (см. backups.hpp).
#include "backups.hpp"
#include "applist.hpp"
#include "backup_mem.hpp"
#include "fileutil.hpp"
#include "../apps/shell.hpp"
#include "../doc/rich.hpp"
#include "../fs/mount.hpp"
#include "../lib/klog.hpp"
#include "../lib/lock.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"
#include "../net/tls.hpp"
#include "../sched/sched.hpp"
#include "../ui/locale.hpp"

namespace yvak::desk::backups {
namespace {
using namespace backup;
constexpr const char* FOLDER = "ЫвакОС-копии";
constexpr const char* README = "ЧИТАЙ.txt";
constexpr int PATH_CAP = 1024;
constexpr u64 PIECE = 512u << 10, SEGMENT = 4u << 20, BIG_FROM = 1u << 20;
constexpr u32 PACK_SMALL = 4u << 20;                       // FAT32 пишет под общим замком: понемногу
constexpr u64 AFTER_LOGIN_MS = 3 * 60 * 1000, RETRY_MS = 30 * 60 * 1000, LOOK_MS = 3000;
const char* const README_TEXT =
    "Здесь резервные копии ЫвакОС. Файлы внутри папок собраны особым образом, чтобы не хранить\r\n"
    "одно и то же дважды, поэтому руками их не меняйте и не удаляйте.\r\n\r\n"
    "Открыть копию или вернуть файлы: ЫвакОС, программа \"Резервные копии\".\r\n";

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int l = (int)strlen(d); if (l < cap) scopy(d + l, s, cap - l); }
void sput(char* d, u64 v, int cap) { char t[24]; int k = 24; t[--k] = 0; do { t[--k] = (char)('0' + v % 10); v /= 10; } while (v); scat(d, t + k, cap); }
void join(char* out, const char* a, const char* b, int cap) { scopy(out, a, cap); int l = (int)strlen(out); if (l && out[l - 1] != '/') scat(out, "/", cap); scat(out, b, cap); }
u64 now() { return wm::nowMs(); }

// ---- папка на диске как хранилище ----
// Каждый раз ищем папку заново по пути: диск могли вынуть посреди работы.
struct DirStore : Storage {
    char dir[PATH_CAP] = "";
    const volatile bool* stop = nullptr;

    fs::Node* node() { return fs::lookup(dir, nullptr); }
    bool save(const char* name, const u8* d, u64 n) override {
        constexpr const char* TMP = "new.tmp";
        fs::BigWrite b;
        bool big = false;
        {
            MutexGuard g(fs::treeLock());
            fs::Node* p = node();
            fs::Node* f = p ? fs::createFile(p, TMP) : nullptr;
            if (!f) return false;
            big = n >= BIG_FROM && fs::bigBegin(f, n, b);
            if (!big && !fs::write(f, reinterpret_cast<const char*>(d), n, false)) { fs::remove(f); return false; }
        }
        for (u64 off = 0; big && off < n; off += SEGMENT)
            if (!fs::bigPart(b, off, d + off, n - off < SEGMENT ? n - off : SEGMENT)) { fs::bigAbort(b); return false; }
        MutexGuard g(fs::treeLock());
        fs::Node* p = node();
        fs::Node* f = p ? fs::find(p, TMP) : nullptr;
        if (!f) { if (big) fs::bigAbort(b); return false; }
        if (big && !fs::bigCommit(f, b)) { fs::remove(f); return false; }
        if (fs::Node* old = fs::find(p, name)) if (!fs::remove(old)) return false;
        return fs::rename(f, name);
    }
    i64 read(const char* name, u64 off, void* to, u64 n) override {
        u8* o = static_cast<u8*>(to);
        u64 at = 0;
        while (at < n) {
            MutexGuard g(fs::treeLock());
            fs::Node* p = node();
            fs::Node* f = p ? fs::find(p, name) : nullptr;
            if (!f) return -1;
            i64 k = fs::readAt(f, off + at, o + at, n - at < PIECE ? n - at : PIECE);
            if (k < 0) return -1;
            if (!k) break;
            at += (u64)k;
        }
        return (i64)at;
    }
    i64 size(const char* name) override {
        MutexGuard g(fs::treeLock());
        fs::Node* p = node();
        fs::Node* f = p ? fs::find(p, name) : nullptr;
        return f ? (i64)fs::sizeOf(f) : -1;
    }
    bool remove(const char* name) override {
        MutexGuard g(fs::treeLock());
        fs::Node* p = node();
        fs::Node* f = p ? fs::find(p, name) : nullptr;
        return f && fs::remove(f);
    }
    void list(void (*fn)(void*, const char*), void* ctx) override {
        MutexGuard g(fs::treeLock());
        fs::Node* p = node();
        if (!p) return;
        fs::list(p);
        for (fs::Node* c = p->firstChild; c; c = c->nextSibling) if (!c->isDir) fn(ctx, c->name);
    }
    u64 bytes() {
        MutexGuard g(fs::treeLock());
        fs::Node* p = node();
        return p ? fs::subtreeBytes(p) : 0;
    }
};
void randomFill(void* p, u64 n) { net::tls::randomBytes(static_cast<u8*>(p), n); }

// Копия как том только для чтения: Файлы, просмотр и копирование работают с ней сами.
struct CopyVolume : vol::Volume {
    DirStore store;
    Repo repo;
    Snap snap;
    CopyVolume() : repo(store, randomFill) { type = vol::FS_YVAK; readOnlyMount = true; }
    u64 rootLoc() override { return 0; }
    bool list(u64 loc, u64, vol::EntryFn fn, void* ctx) override {
        if (loc >= snap.nodes.n) return false;
        const backup::Node& d = snap.nodes[loc];
        auto* e = static_cast<vol::Entry*>(heap::kmalloc(sizeof(vol::Entry)));
        if (!e) return false;
        for (u32 i = d.first; i < d.first + d.count; ++i) {
            const backup::Node& a = snap.nodes[i];
            scopy(e->name, snap.name(i), sizeof(e->name));
            e->dir = a.dir(); e->hidden = e->name[0] == '.';
            e->size = a.dir() ? 0 : a.size; e->mtime = a.mtime; e->loc = i; e->slot = 0;
            if (!fn(ctx, *e)) break;
        }
        heap::kfree(e);
        return true;
    }
    i64 read(u64 loc, u64, u64 off, void* buf, u64 len, vol::Cursor*) override { return loc < snap.nodes.n ? repo.read(snap, (u32)loc, off, buf, len) : -1; }
    u64 totalBytes() override { return 0; }
    u64 freeBytes() override { return 0; }
};

// ---- что просили и что получилось ----
struct Job {
    Op op = B_NONE;
    bool automatic = false;
    char path[PATH_CAP] = "", to[PATH_CAP] = "", pass[256] = "";
    u32 copy = 0;
    Mode mode = M_MISSING;
};
Lock g_lock;                                               // g_job, g_ready, g_state, g_conf
Job g_job;
bool g_ready = false;
State g_state;
Progress g_prog;

struct Conf {                                              // настройки глазами потока
    char home[256] = "", user[64] = "", id[40] = "", skip[1024] = "";
    int every = 24;                                        // часов, 0 - только руками
    u64 since = 0;                                         // когда вошли
} g_conf;
u32 g_confSeq = 1;
bool g_newId = false;                                      // номер нового хранилища ещё не в настройках
char g_openPath[PATH_CAP] = "";                            // показать папку, когда вернёмся в интерфейс

struct { char path[PATH_CAP] = ""; Past item[MAX_HISTORY]; int n = 0; bool ready = false; } g_hist;

// Дальше - только поток копий.
char g_dir[PATH_CAP] = "";                                 // папка хранилища, если диск на месте
fs::Node* g_openRoot = nullptr;
CopyVolume* g_openVol = nullptr;
u64 g_nextTry = 0;
u32 g_lastCopy = 0;

const char* why(Result r) {
    switch (r) {
        case OK: return "";
        case NONE: return "Диск с копиями не найден.";
        case WRONG: return "Пароль не подошёл.";
        case BROKEN: return "Копия повреждена и не читается.";
        case NOMEM: return "Не хватило памяти.";
        case NO_WRITE: return "Диск не записывает: он заполнен, защищён от записи или отключён.";
        case STOPPED: return "Остановлено. Готовая часть пригодится в следующий раз.";
        case NEED_PASS: return "Копии под паролем, введите его ещё раз.";
    }
    return "";
}
void hexId(const u8* id, char* o) { for (int i = 0; i < 16; ++i) { o[i * 2] = "0123456789abcdef"[id[i] >> 4]; o[i * 2 + 1] = "0123456789abcdef"[id[i] & 15]; } o[32] = 0; }

// ---- ключ на этом компьютере: копии по расписанию не спрашивают пароль ----
constexpr const char* KEY_DIR = "копии";
bool saveKey(const char* idHex, const u8* key) {
    MutexGuard g(fs::treeLock());
    fs::Node* f = fs::createFile(appDataDir(KEY_DIR), idHex);
    if (!f || !fs::write(f, reinterpret_cast<const char*>(key), 32, false)) return false;
    f->mode = 0600;
    return true;
}
bool loadKey(const char* idHex, u8* key) {
    MutexGuard g(fs::treeLock());
    fs::Node* f = fs::find(appDataDir(KEY_DIR), idHex);
    return f && fs::sizeOf(f) == 32 && fs::readAt(f, 0, key, 32) == 32;
}
Result unlock(Repo& r, const char* idHex) {
    u8 key[32];
    bool have = loadKey(idHex, key);
    Result o = r.open(nullptr, have ? key : nullptr);
    sealed::wipe(key, sizeof(key));
    return o;
}

// ---- поиск диска ----
bool headId(const char* dir, char* idHex, bool& isSealed) {
    DirStore s;
    scopy(s.dir, dir, sizeof(s.dir));
    u8 h[32];
    if (s.read("head.yvk", 0, h, sizeof(h)) != sizeof(h) || memcmp(h, "YBACK1\0\0", 8)) return false;
    hexId(h + 8, idHex);
    isSealed = h[24] != 0;
    return true;
}
// fn(папка хранилища, том) для каждого хранилища на подключённых дисках, true - хватит.
template <typename F> bool eachStore(const char* onlyDisk, F fn) {
    for (int i = 0; i < mount::MAX_MOUNTS; ++i) {
        char base[PATH_CAP], names[8][128];
        int n = 0;
        {
            MutexGuard g(fs::treeLock());
            const mount::Mounted* m = mount::at(i);
            if (!m || !m->root) continue;
            fs::pathOf(m->root, base, sizeof(base));
            if (onlyDisk && strcmp(base, onlyDisk)) continue;
            fs::Node* d = fs::list(m->root) ? fs::find(m->root, FOLDER) : nullptr;
            if (!d || !d->isDir || !fs::list(d)) continue;
            for (fs::Node* c = d->firstChild; c && n < 8; c = c->nextSibling) if (c->isDir) scopy(names[n++], c->name, sizeof(names[0]));
        }
        scat(base, "/", sizeof(base)); scat(base, FOLDER, sizeof(base));
        for (int k = 0; k < n; ++k) { char p[PATH_CAP]; join(p, base, names[k], sizeof(p)); if (fn(p, i)) return true; }
    }
    return false;
}
void refresh(const Conf& c) {
    State s;
    s.on = c.id[0];
    char found[PATH_CAP] = "";
    if (s.on) eachStore(nullptr, [&](const char* dir, int m) {
        char id[40];
        if (!headId(dir, id, s.sealed) || strcmp(id, c.id)) return false;
        MutexGuard g(fs::treeLock());
        const mount::Mounted* mt = mount::at(m);
        if (!mt) return false;
        scopy(found, dir, sizeof(found));
        s.here = true;
        scopy(s.disk, mt->name, sizeof(s.disk));
        s.freeBytes = mt->v ? mt->v->freeBytes() : 0;
        s.sameDisk = !mt->removable && mount::homeOnDisk() && fs::lookup(c.home, nullptr) && mount::onHome(fs::lookup(c.home, nullptr)) && mt->dev == mount::homeDev();
        return true;
    });
    scopy(g_dir, found, sizeof(g_dir));
    if (s.here) {
        DirStore st;
        scopy(st.dir, found, sizeof(st.dir));
        Repo r(st, randomFill);
        Buf<u32> t;
        r.snaps(t);
        for (u64 i = 0; i < t.n && s.n < MAX_COPIES; ++i) s.copies[s.n++] = t[i];
        s.usedBytes = st.bytes();
        g_lastCopy = s.n ? s.copies[0] : 0;
    }
    Guard g(g_lock);
    g_state.on = s.on; g_state.here = s.here; g_state.sealed = s.sealed; g_state.sameDisk = s.sameDisk;
    if (s.here) scopy(g_state.disk, s.disk, sizeof(g_state.disk));
    g_state.freeBytes = s.freeBytes; g_state.usedBytes = s.usedBytes; g_state.n = s.n;
    for (int i = 0; i < s.n; ++i) g_state.copies[i] = s.copies[i];
}

// ---- обход дома ----
bool skipped(const Conf& c, u32 parent, const char* name) {
    static const char* const NEVER[] = { ".корзина", ".версии", ".cache", ".кэш", ".journal" };
    if (parent) return false;
    for (const char* s : NEVER) if (!strcmp(name, s)) return true;
    for (const char* s = c.skip; *s;) {
        int n = 0;
        while (s[n] && s[n] != '\n') ++n;
        if (!strncmp(name, s, (u64)n) && !name[n] && n) return true;
        s += n; if (*s) ++s;
    }
    return false;
}
void pathIn(const Snap& s, u32 i, const char* base, char* out, int cap) {
    u32 chain[128];
    int n = 0;
    for (u32 k = i; k && n < 128; k = s.nodes[k].parent) chain[n++] = k;
    scopy(out, base, cap);
    while (n--) { scat(out, "/", cap); scat(out, s.name(chain[n]), cap); }
}
Result scan(const Conf& c, Snap& s) {
    s.clear();
    s.stamp = fs::nowStamp();
    if (s.stamp <= g_lastCopy) s.stamp = g_lastCopy + 1;   // часы перевели назад
    backup::Node root = {};
    root.mode = backup::Node::DIR | 0755;
    if (!s.names.add(c.home, strlen(c.home) + 1) || !s.nodes.push(root)) return NOMEM;
    char p[PATH_CAP];
    for (u32 i = 0; i < s.nodes.n; ++i) {
        if (g_prog.stop) return STOPPED;
        if (!s.nodes[i].dir()) continue;
        pathIn(s, i, c.home, p, sizeof(p));
        MutexGuard g(fs::treeLock());
        fs::Node* d = fs::lookup(p, nullptr);
        if (!d || !d->isDir || !fs::list(d)) { if (!i) return BROKEN; continue; }
        const int disk = mount::find(d);
        const u32 first = (u32)s.nodes.n;
        for (fs::Node* k = d->firstChild; k; k = k->nextSibling) {
            if (k->flags & (fs::NF_VIRTUAL | fs::NF_GONE | fs::NF_MOUNT) || !goodName(k->name) || skipped(c, i, k->name)) continue;
            if (k->isDir && mount::find(k) != disk) continue;
            // Ключ от копий внутри самих копий: под паролем он не нужен, а искать его там станут первым.
            if (!strcmp(k->name, KEY_DIR) && !strcmp(d->name, ".ывак")) continue;
            if (s.nodes.n >= MAX_NODES) break;
            backup::Node a = {};
            a.parent = i; a.name = (u32)s.names.n;
            a.mode = (k->mode & 0777) | (k->isDir ? backup::Node::DIR : 0);
            a.size = k->isDir ? 0 : fs::sizeOf(k);
            a.mtime = k->mtime;
            if (!s.names.add(k->name, strlen(k->name) + 1) || !s.nodes.push(a)) return NOMEM;
        }
        s.nodes[i].count = (u32)s.nodes.n - first;
        s.nodes[i].first = s.nodes[i].count ? first : 0;
    }
    return OK;
}
struct HomeSource : Source {
    const Snap& s;
    const char* home;
    u32 was = ~0u;
    char p[PATH_CAP];
    HomeSource(const Snap& a, const char* h) : s(a), home(h) {}
    i64 read(u32 node, u64 off, void* d, u64 n) override {
        if (node != was) { pathIn(s, node, home, p, sizeof(p)); was = node; }
        MutexGuard g(fs::treeLock());
        fs::Node* f = fs::lookup(p, nullptr);
        return f && !f->isDir ? fs::readAt(f, off, d, n) : -1;
    }
};

// Проредить старые копии и убрать лишние куски. force - освободить место любой ценой.
bool tidy(Repo& r, bool force) {
    Buf<u32> t;
    r.snaps(t);
    if (t.n < 2) return false;
    Buf<u8> keep;
    if (!keep.size(t.n)) return false;
    thin(t.d, (int)t.n, fs::nowStamp(), COPIES, 4, reinterpret_cast<bool*>(keep.d));
    u32 gone = 0;
    for (u64 i = 0; i < t.n; ++i) if (!keep[i] && r.removeSnap(t[i])) ++gone;
    if (!gone && force && r.removeSnap(t[t.n - 1])) ++gone;
    if (!gone) return false;
    u32 packs = 0;
    Result c = r.clean(g_prog, &packs);
    klog::f("копии: убрано старых %u, пачек %u%s\n", gone, packs, c == OK ? "" : ", уборка не закончена");
    return true;
}

Result doRun(const Conf& c, char* note, int cap) {
    if (!g_dir[0]) return NONE;
    DirStore st;
    scopy(st.dir, g_dir, sizeof(st.dir));
    Repo r(st, randomFill);
    if (Result o = unlock(r, c.id); o != OK) return o;
    {
        MutexGuard g(fs::treeLock());
        fs::Node* d = st.node();
        int m = d ? mount::find(d) : -1;
        const mount::Mounted* mt = m >= 0 ? mount::at(m) : nullptr;
        if (mt && mt->v && mt->v->type != vol::FS_EXFAT) r.packFull = PACK_SMALL;
    }
    if (Result o = r.loadIndex(); o != OK) return o;
    Buf<u32> t;
    r.snaps(t);
    Snap prev;
    bool have = false;
    for (u64 i = 0; i < t.n && !have; ++i) have = r.loadSnap(t[i], prev) == OK;
    Result o = NO_WRITE;
    // Места не хватило: старые копии уступают новой, но не больше нескольких за раз.
    for (int tries = 0; tries < 4 && o == NO_WRITE; ++tries) {
        if (tries && !tidy(r, true)) break;
        Snap next;
        if (o = scan(c, next); o != OK) return o;
        HomeSource src(next, c.home);
        g_prog.done = g_prog.total = 0; g_prog.files = g_prog.lost = 0;
        o = r.store(next, have ? &prev : nullptr, src, g_prog);
        if (o == OK) g_lastCopy = next.stamp;
        if (!st.node()) return NONE;
    }
    if (o != OK) return o;
    if (!g_openVol) tidy(r, false);
    char size[32];
    sizeText(g_prog.stored, size);
    scopy(note, locale::part("Копия готова. Нового записано: "), cap);
    scat(note, size, cap);
    if (g_prog.lost) { scat(note, locale::part(". Не прочиталось файлов: "), cap); sput(note, g_prog.lost, cap); }
    return OK;
}

Result doSetup(const Job& j, const Conf& c, char* newId) {
    char base[PATH_CAP], dir[PATH_CAP], name[128];
    join(base, j.path, FOLDER, sizeof(base));
    u8 tag[4];
    randomFill(tag, 4);
    scopy(name, c.user, 100);
    scat(name, "-", sizeof(name));
    char hex[9];
    for (int i = 0; i < 4; ++i) { hex[i * 2] = "0123456789abcdef"[tag[i] >> 4]; hex[i * 2 + 1] = "0123456789abcdef"[tag[i] & 15]; }
    hex[8] = 0;
    scat(name, hex, sizeof(name));
    join(dir, base, name, sizeof(dir));
    {
        MutexGuard g(fs::treeLock());
        fs::Node* disk = fs::lookup(j.path, nullptr);
        if (!disk) return NONE;
        fs::Node* b = fs::find(disk, FOLDER);
        if (!b) b = fs::mkdir(disk, FOLDER);
        if (!b || !fs::mkdir(b, name)) return NO_WRITE;
        if (!fs::find(b, README)) if (fs::Node* f = fs::createFile(b, README)) fs::write(f, README_TEXT, strlen(README_TEXT), false);
    }
    DirStore st;
    scopy(st.dir, dir, sizeof(st.dir));
    Repo r(st, randomFill);
    if (Result o = r.create(j.pass); o != OK) return o;
    hexId(r.id, newId);
    return !r.sealed_ || saveKey(newId, r.key) ? OK : NO_WRITE;
}
Result doAttach(const Job& j, char* newId) {
    DirStore st;
    scopy(st.dir, j.path, sizeof(st.dir));
    Repo r(st, randomFill);
    if (Result o = r.open(j.pass); o != OK) return o;
    hexId(r.id, newId);
    return !r.sealed_ || saveKey(newId, r.key) ? OK : NO_WRITE;
}

void shutOpen() {
    if (!g_openVol) return;
    MutexGuard g(fs::treeLock());
    mount::detachVolume(g_openRoot);
    delete g_openVol;                                      // узлы на него больше не смотрят, чтение шло под этим же замком
    g_openVol = nullptr; g_openRoot = nullptr;
}
Result loadCopy(const Conf& c, u32 copy, CopyVolume& v) {
    if (!g_dir[0]) return NONE;
    scopy(v.store.dir, g_dir, sizeof(v.store.dir));
    if (Result o = unlock(v.repo, c.id); o != OK) return o;
    if (Result o = v.repo.loadIndex(); o != OK) return o;
    return v.repo.loadSnap(copy, v.snap);
}
Result doOpen(const Conf& c, u32 copy, char* root, int cap) {
    shutOpen();
    auto* v = new CopyVolume;
    if (Result o = loadCopy(c, copy, *v); o != OK) { delete v; return o; }
    char name[64] = "Копия ", when[32];
    dateText(copy, when);
    for (char* s = when; *s; ++s) if (*s == ':') *s = '-';
    scat(name, when, sizeof(name));
    MutexGuard g(fs::treeLock());
    fs::Node* media = fs::mkdirs("/media");
    fs::Node* n = media ? mount::attachVolume(media, name, v) : nullptr;
    if (!n) { delete v; return NOMEM; }
    g_openVol = v; g_openRoot = n;
    fs::pathOf(n, root, (u64)cap);
    return OK;
}

// ---- возврат ----
bool sameContent(Repo& r, const Snap& s, u32 i, const char* path, Bytes& buf) {
    const backup::Node& a = s.nodes[i];
    u64 off = 0;
    for (u32 k = 0; k < a.pieces; ++k) {
        const Hash& h = s.refs[a.piece + k];
        const Piece* p = r.find(h);
        if (!p) return false;
        for (u64 got = 0; got < p->raw;) {
            MutexGuard g(fs::treeLock());
            fs::Node* f = fs::lookup(path, nullptr);
            u64 want = p->raw - got < PIECE ? p->raw - got : PIECE;
            if (!f || fs::readAt(f, off + got, buf.d + got, want) != (i64)want) return false;
            got += want;
        }
        if (!same(sha(buf.d, p->raw), h)) return false;
        off += p->raw;
    }
    return true;
}
// Файл из копии на диск. Пишется рядом под временным именем, на место встаёт готовым.
Result putFile(Repo& r, const Snap& s, u32 i, const char* path, Bytes& buf) {
    const backup::Node& a = s.nodes[i];
    char dir[PATH_CAP], tmp[PATH_CAP];
    scopy(dir, path, sizeof(dir));
    int cut = (int)strlen(dir);
    while (cut > 0 && dir[cut] != '/') --cut;
    dir[cut] = 0;
    join(tmp, dir, ".вернуть.tmp", sizeof(tmp));
    fs::BigWrite b;
    char* all = nullptr;
    bool big = false;
    {
        MutexGuard g(fs::treeLock());
        fs::Node* f = fs::writePath(tmp, "", 0);
        if (!f) return NO_WRITE;
        big = a.size >= BIG_FROM && fs::bigBegin(f, a.size, b);
    }
    if (!big && a.size && !(all = static_cast<char*>(heap::kmalloc(a.size)))) return NOMEM;
    Result o = OK;
    for (u64 off = 0; off < a.size && o == OK; off += SEGMENT) {
        u64 n = a.size - off < SEGMENT ? a.size - off : SEGMENT;
        if (g_prog.stop) o = STOPPED;
        else if (r.read(s, i, off, big ? buf.d : reinterpret_cast<u8*>(all) + off, n) != (i64)n) o = BROKEN;
        else if (big && !fs::bigPart(b, off, buf.d, n)) o = NO_WRITE;
        else g_prog.done = g_prog.done + n;
    }
    MutexGuard g(fs::treeLock());
    fs::Node* f = fs::lookup(tmp, nullptr);
    if (big) { if (o == OK && f) { if (!fs::bigCommit(f, b)) o = NO_WRITE; } else fs::bigAbort(b); }
    else if (o == OK && f && a.size && !fs::write(f, all, a.size, false)) o = NO_WRITE;
    if (all) heap::kfree(all);
    if (!f) return o == OK ? NO_WRITE : o;
    if (o == OK && !fs::rename(f, path + cut + 1)) o = NO_WRITE;
    if (o != OK) { fs::remove(f); return o; }
    f->mtime = a.mtime;
    if (!f->ext) f->mode = (u16)((f->mode & ~0777) | (a.mode & 0777));
    return OK;
}
// Лежит в скрытой папке верхнего уровня: настройки, сеанс, ключи.
bool inSystem(const Snap& s, u32 i) {
    while (s.nodes[i].parent) i = s.nodes[i].parent;
    return s.name(i)[0] == '.';
}
struct Tally { u32 back = 0, replaced = 0, same = 0, bad = 0; };
Result doRestore(const Conf& c, u32 copy, Mode mode, Tally& t) {
    CopyVolume v;
    if (Result o = loadCopy(c, copy, v); o != OK) return o;
    const Snap& s = v.snap;
    Bytes buf;
    if (!buf.size(MAX_PIECE)) return NOMEM;
    char aside[PATH_CAP] = "", p[PATH_CAP];
    for (u64 i = 0; i < s.nodes.n; ++i) if (!s.nodes[i].dir()) g_prog.total = g_prog.total + s.nodes[i].size;
    u64 base = 0;
    for (u32 i = 1; i < s.nodes.n; ++i) {
        const backup::Node& a = s.nodes[i];
        if (g_prog.stop) return STOPPED;
        pathIn(s, i, c.home, p, sizeof(p));
        if (strlen(p) >= PATH_CAP - 40) { ++t.bad; continue; }
        g_prog.done = base;
        base += a.dir() ? 0 : a.size;
        bool have, isDir = false;
        u64 size = 0; u32 mtime = 0;
        {
            MutexGuard g(fs::treeLock());
            fs::Node* n = fs::lookup(p, nullptr);
            have = n;
            if (n) { isDir = n->isDir; size = fs::sizeOf(n); mtime = n->mtime; }
            if (a.dir()) { if (!have) fs::mkdirs(p); continue; }
        }
        if (a.mode & backup::Node::LOST) { ++t.bad; continue; }
        g_prog.files = g_prog.files + 1;
        if (have) {
            // Настройки работающей системы не подменяем: она держит их в памяти и тут же запишет свои.
            if (isDir || mode == M_MISSING || inSystem(s, i)) { ++t.same; continue; }
            if (size == a.size && (mtime == a.mtime || sameContent(v.repo, s, i, p, buf))) { ++t.same; continue; }
            MutexGuard g(fs::treeLock());
            fs::Node* n = fs::lookup(p, nullptr);
            fs::Node* bin = trashDir();
            if (!aside[0] && bin) {
                char nm[128];
                fs::uniqueName(bin, "До возврата из копии", nullptr, nm, sizeof(nm));
                if (fs::Node* d = fs::mkdir(bin, nm)) fs::pathOf(d, aside, sizeof(aside));
            }
            fs::Node* d = aside[0] ? fs::lookup(aside, nullptr) : nullptr;
            char nm[256];
            if (!n || !d) { ++t.bad; continue; }
            fs::uniqueName(d, n->name, nullptr, nm, sizeof(nm));
            if ((strcmp(nm, n->name) && !fs::rename(n, nm)) || !fs::move(n, d)) { ++t.bad; continue; }
            ++t.replaced;
        }
        Result o = putFile(v.repo, s, i, p, buf);
        if (o == NO_WRITE || o == NOMEM || o == STOPPED) return o;
        if (o != OK) { ++t.bad; continue; }
        ++t.back;
    }
    return OK;
}
Result doExtract(const Conf& c, const Job& j) {
    CopyVolume v;
    if (Result o = loadCopy(c, j.copy, v); o != OK) return o;
    int h = (int)strlen(c.home);
    if (strncmp(j.path, c.home, (u64)h)) return NONE;
    u32 i = v.snap.find(j.path + h);
    if (!i || v.snap.nodes[i].dir()) return NONE;
    Bytes buf;
    if (!buf.size(SEGMENT)) return NOMEM;
    g_prog.total = v.snap.nodes[i].size;
    { MutexGuard g(fs::treeLock()); if (fs::lookup(j.to, nullptr)) return NO_WRITE; }
    return putFile(v.repo, v.snap, i, j.to, buf);
}
Result doHistory(const Conf& c, const char* path) {
    if (!g_dir[0]) return NONE;
    CopyVolume v;
    scopy(v.store.dir, g_dir, sizeof(v.store.dir));
    if (Result o = unlock(v.repo, c.id); o != OK) return o;
    int h = (int)strlen(c.home), n = 0;
    Buf<u32> t;
    v.repo.snaps(t);
    Hash first = {};
    u64 size = ~0ull;
    if (strncmp(path, c.home, (u64)h)) return OK;
    // Идём от старых к новым: показываем ту копию, где это содержимое появилось.
    Past list[MAX_HISTORY];
    for (u64 k = t.n; k-- > 0 && n < MAX_HISTORY;) {
        if (g_prog.stop) return STOPPED;
        if (v.repo.loadSnap(t[k], v.snap) != OK) continue;
        u32 i = v.snap.find(path + h);
        if (!i || v.snap.nodes[i].dir() || v.snap.nodes[i].mode & backup::Node::LOST) continue;
        const backup::Node& a = v.snap.nodes[i];
        Hash all = sha(v.snap.refs.d + a.piece, (u64)a.pieces * sizeof(Hash));
        if (a.size == size && same(all, first)) continue;
        first = all; size = a.size;
        list[n++] = { t[k], a.mtime, a.size };
    }
    Guard g(g_lock);
    for (int i = 0; i < n; ++i) g_hist.item[i] = list[n - 1 - i];
    g_hist.n = n;
    return OK;
}

// ---- поток ----
void storeId(const char* id) {
    Guard g(g_lock);
    scopy(g_conf.id, id, sizeof(g_conf.id));
    g_newId = true;
}
void openLater(const char* path) {
    Guard g(g_lock);
    scopy(g_openPath, path, sizeof(g_openPath));
}
void finish(const Job& j, Result r, const char* note) {
    if (r != OK && r != STOPPED) klog::f("копии: дело %d не вышло: %s\n", (int)j.op, why(r));
    Guard g(g_lock);
    scopy(g_state.trouble, r == OK ? "" : why(r), sizeof(g_state.trouble));
    scopy(g_state.note, r == OK ? note : "", sizeof(g_state.note));
    g_state.op = B_NONE;
    ++g_state.seq;
}
void perform(Job& j, Conf& c) {
    char note[200] = "", root[PATH_CAP] = "", id[40] = "";
    Result r = OK;
    { Guard g(g_lock); g_state.op = j.op; g_state.automatic = j.automatic; }
    g_prog.done = g_prog.total = g_prog.stored = 0; g_prog.files = g_prog.lost = 0; g_prog.stop = false;
    switch (j.op) {
        case B_SETUP: case B_ATTACH:
            r = j.op == B_SETUP ? doSetup(j, c, id) : doAttach(j, id);
            sealed::wipe(j.pass, sizeof(j.pass));
            if (r != OK) break;
            scopy(c.id, id, sizeof(c.id));
            storeId(id);
            refresh(c);
            { Guard g(g_lock); g_state.op = B_RUN; }
            [[fallthrough]];
        case B_RUN:
            r = doRun(c, note, sizeof(note));
            if (r == OK) g_nextTry = 0;
            else g_nextTry = now() + RETRY_MS;
            break;
        case B_OPEN: r = doOpen(c, j.copy, root, sizeof(root)); break;
        case B_VERIFY: {
            CopyVolume v;
            u32 bad = 0;
            r = loadCopy(c, j.copy, v);
            if (r == OK) r = v.repo.verify(v.snap, g_prog, bad);
            if (r == OK && bad) { r = BROKEN; notify("Копия повреждена", "Часть файлов в ней не читается. Сделайте новую копию, а диск проверьте.", "shield-alert", N_ERROR); }
            else if (r == OK) scopy(note, "Копия цела: прочитан и сверен каждый файл.", sizeof(note));
            break;
        }
        case B_FORGET: {
            shutOpen();
            DirStore st;
            scopy(st.dir, g_dir, sizeof(st.dir));
            Repo repo(st, randomFill);
            r = g_dir[0] ? unlock(repo, c.id) : NONE;
            if (r == OK && !repo.removeSnap(j.copy)) r = NO_WRITE;
            if (r == OK) r = repo.clean(g_prog);
            if (r == OK) scopy(note, "Копия удалена.", sizeof(note));
            break;
        }
        case B_RESTORE: {
            Tally t;
            r = doRestore(c, j.copy, j.mode, t);
            if (r == OK) {
                scopy(note, locale::part("Возвращено файлов: "), sizeof(note)); sput(note, t.back, sizeof(note));
                if (t.replaced) scat(note, locale::part(". Прежние лежат в Корзине"), sizeof(note));
                if (t.bad) { scat(note, locale::part(". Не вернулось: "), sizeof(note)); sput(note, t.bad, sizeof(note)); }
            }
            break;
        }
        case B_HISTORY: r = doHistory(c, j.path); { Guard g(g_lock); g_hist.ready = true; } break;
        case B_EXTRACT: r = doExtract(c, j); break;
        case B_NONE: break;
    }
    if (j.op != B_HISTORY && j.op != B_OPEN) refresh(c);
    if (j.op == B_HISTORY && r == NONE) r = OK;
    bool told = j.op == B_RUN || j.op == B_RESTORE || j.op == B_SETUP || j.op == B_ATTACH;
    finish(j, r, note);
    if (j.op == B_OPEN && r == OK) openLater(root);
    if (told && r == OK && !j.automatic) notify(j.op == B_RESTORE ? "Файлы возвращены" : "Резервная копия готова", note, "archive", N_OK);
    else if (told && r != OK && r != STOPPED && r != WRONG && !(j.automatic && r == NONE)) notify("Резервная копия не удалась", why(r), "archive", N_WARN);
}

bool dueNow(const Conf& c) {
    if (!c.id[0] || !g_dir[0] || !c.every || now() - c.since < AFTER_LOGIN_MS || now() < g_nextTry) return false;
    u32 t = fs::nowStamp();
    return t > g_lastCopy && t - g_lastCopy >= (u32)c.every * HOUR;
}
[[noreturn]] void worker() {
    Conf c;
    u32 seen = 0;
    u64 looked = 0;
    for (;;) {
        Job* j = new Job;
        bool go = false;
        {
            Guard g(g_lock);
            if (seen != g_confSeq) { if (strcmp(c.home, g_conf.home)) looked = 0; c = g_conf; seen = g_confSeq; looked = 0; }
            if (g_ready) { *j = g_job; sealed::wipe(g_job.pass, sizeof(g_job.pass)); go = true; }
        }
        if (!c.home[0]) shutOpen();
        if (!looked || now() - looked > LOOK_MS) {
            // Диски перебираем, только когда их набор поменялся.
            static u32 was = ~0u;
            u32 sig = mount::changes();
            if (!looked || sig != was) { was = sig; refresh(c); if (g_openVol && !fs::lookup(g_dir, nullptr)) shutOpen(); }
            looked = now();
        }
        if (go && c.home[0]) {
            perform(*j, c);
            { Guard g(g_lock); g_ready = false; g_job.op = B_NONE; }
        } else if (go) { Guard g(g_lock); g_ready = false; }
        else if (c.home[0] && dueNow(c)) { j->op = B_RUN; j->automatic = true; perform(*j, c); }
        delete j;
        sched::nap(200);
    }
}

bool ask(Job& j) {
    {
        Guard g(g_lock);
        if (g_ready || g_state.op != B_NONE || !g_conf.home[0]) return false;
        g_job = j;
        g_state.op = j.op; g_state.automatic = false;
        g_state.trouble[0] = g_state.note[0] = 0;
        g_ready = true;
    }
    sealed::wipe(j.pass, sizeof(j.pass));
    return true;
}
bool askCopy(Op op, u32 copy, Mode mode = M_MISSING) {
    Job* j = new Job;
    j->op = op; j->copy = copy; j->mode = mode;
    bool ok = ask(*j);
    delete j;
    return ok;
}
bool askPath(Op op, const char* path, const char* pass) {
    Job* j = new Job;
    j->op = op;
    scopy(j->path, path, sizeof(j->path));
    scopy(j->pass, pass ? pass : "", sizeof(j->pass));
    bool ok = ask(*j);
    delete j;
    return ok;
}
}

void tick() {
    static u64 last = 0;
    static int tid = -1;
    u64 t = now();
    if (last && t - last < 500) return;
    last = t;
    const char* home = shell::userHome();
    if (strncmp(home, "/home/", 6)) home = "";
    char id[40] = "", go[PATH_CAP] = "";
    {
        Guard g(g_lock);
        if (g_newId) { scopy(id, g_conf.id, sizeof(id)); g_newId = false; }
        if (g_openPath[0]) { scopy(go, g_openPath, sizeof(go)); g_openPath[0] = 0; }
    }
    if (id[0]) setCfg("backup.id", id);
    if (go[0]) launch("files", go);
    const char* cid = cfg("backup.id");
    const char* skip = cfg("backup.skip");
    int every = cfgInt("backup.every", 24);
    {
        Guard g(g_lock);
        if (!g_newId && (strcmp(home, g_conf.home) || strcmp(cid, g_conf.id) || strcmp(skip, g_conf.skip) || every != g_conf.every)) {
            if (strcmp(home, g_conf.home)) {
                g_conf.since = t;
                scopy(g_conf.home, home, sizeof(g_conf.home));
                const char* u = home;
                for (const char* s = home; *s; ++s) if (*s == '/') u = s + 1;
                scopy(g_conf.user, u, sizeof(g_conf.user));
            }
            scopy(g_conf.id, cid, sizeof(g_conf.id));
            scopy(g_conf.skip, skip, sizeof(g_conf.skip));
            g_conf.every = every;
            ++g_confSeq;
        }
    }
    if (tid < 0 && home[0]) {
        tid = sched::create(worker, 192 * 1024);
        if (tid < 0) return;
        sched::setName(tid, "Резервные копии");
        sched::setAnyCpu(tid);
    }
}
State state() {
    Guard g(g_lock);
    State s = g_state;
    s.done = g_prog.done; s.total = g_prog.total; s.files = g_prog.files;
    if (!g_conf.id[0]) s.on = false;
    return s;
}

bool setup(const char* disk, const char* pass) { return askPath(B_SETUP, disk, pass); }
bool attach(const char* folder, const char* pass) { return askPath(B_ATTACH, folder, pass); }
bool run() { return askCopy(B_RUN, 0); }
bool open(u32 copy) { return askCopy(B_OPEN, copy); }
bool showing(fs::Node* n) { MutexGuard g(fs::treeLock()); return n && g_openRoot && (n == g_openRoot || fs::isAncestor(g_openRoot, n)); }
bool restore(u32 copy, Mode mode) { return askCopy(B_RESTORE, copy, mode); }
bool verify(u32 copy) { return askCopy(B_VERIFY, copy); }
bool forget(u32 copy) { return askCopy(B_FORGET, copy); }
void stop() { g_prog.stop = true; }
void turnOff() { stop(); setCfg("backup.id", ""); }
const char* skipList() { return cfg("backup.skip"); }
void setSkip(const char* list) { setCfg("backup.skip", list); }

bool existing(const char* disk, char* folder, int cap, bool& isSealed) {
    return eachStore(disk, [&](const char* dir, int) {
        char id[40];
        if (!headId(dir, id, isSealed)) return false;
        scopy(folder, dir, cap);
        return true;
    });
}
bool history(const char* path) {
    { Guard g(g_lock); if (g_ready || g_state.op != B_NONE) return false; scopy(g_hist.path, path, sizeof(g_hist.path)); g_hist.n = 0; g_hist.ready = false; }
    return askPath(B_HISTORY, path, nullptr);
}
bool historyReady(const char* path, Past* out, int& n) {
    Guard g(g_lock);
    if (!g_hist.ready || strcmp(g_hist.path, path)) return false;
    n = g_hist.n;
    for (int i = 0; i < n; ++i) out[i] = g_hist.item[i];
    return true;
}
bool extract(const char* path, u32 copy, const char* to) {
    Job* j = new Job;
    j->op = B_EXTRACT; j->copy = copy;
    scopy(j->path, path, sizeof(j->path));
    scopy(j->to, to, sizeof(j->to));
    bool ok = ask(*j);
    delete j;
    return ok;
}
}
