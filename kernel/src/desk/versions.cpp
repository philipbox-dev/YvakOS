// ЫвакОС - прежние версии файлов (см. versions.hpp).
//
// Перехват зовётся под замком дерева и делает одно: копирует старое содержимое в память. На
// диск его кладёт поток "Прежние версии". Файл, который сохраняют раз за разом, откладывается
// не чаще раза в пять минут, а старые версии редеют: день хранятся все, неделю по одной в
// час, месяц по одной в день, полгода по одной в неделю.
#include "versions.hpp"
#include "fileundo.hpp"
#include "fileutil.hpp"
#include "version_index.hpp"
#include "backup_mem.hpp"
#include "../apps/shell.hpp"
#include "../doc/rich.hpp"
#include "../fs/mount.hpp"
#include "../fs/writeback.hpp"
#include "../lib/klog.hpp"
#include "../lib/lock.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include "../sched/sched.hpp"

namespace yvak::desk::versions {
namespace {
using doc::Vec;
using vers::PATH_CAP;
constexpr const char* DIR = ".версии";
constexpr const char* INDEX = "список";
constexpr u64 MAX_DISK = 8u << 20, MAX_RAM = 1u << 20;     // больше - дело резервных копий
constexpr u64 CAP_DISK = 1u << 30, CAP_RAM = 16u << 20;    // место на все версии
constexpr u64 QUEUE_BYTES = 64u << 20, EVENT_AGE_MS = 1500, TRIM_MS = 10 * 60 * 1000;
constexpr u64 REST_MS = 5 * 60 * 1000;                     // не чаще одного раза на файл
constexpr int MAX_EVENTS = 64, RECENT = 128, MAX_FILES = 20000, PER_FILE = 60;
constexpr backup::Step KEEP[] = { { backup::DAY, 0 }, { 7 * backup::DAY, backup::HOUR }, { 30 * backup::DAY, backup::DAY }, { 180 * backup::DAY, 7 * backup::DAY } };

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

// ---- перехват ----
enum What { E_KEEP, E_MOVED, E_GONE };
struct Event {
    What what;
    char *path, *to;                                       // строки и данные в куче
    char* data; u64 size;
    u32 stamp;
    u64 at;
    void free() { if (path) heap::kfree(path); if (to) heap::kfree(to); if (data) heap::kfree(data); path = to = data = nullptr; }
};
Lock g_qLock;
Event g_q[MAX_EVENTS];
int g_qn = 0;
u64 g_qBytes = 0;
struct Seen { u64 path, at; } g_seen[RECENT];              // под замком дерева
char g_home[256] = "";                                     // пусто - выключено; меняется под замком дерева
bool g_onDisk = false;

char* dup(const char* s) {
    u64 n = strlen(s) + 1;
    char* d = static_cast<char*>(heap::kmalloc(n));
    if (d) memcpy(d, s, n);
    return d;
}
bool push(Event e) {
    e.at = wm::nowMs();
    {
        Guard g(g_qLock);
        if (g_qn < MAX_EVENTS && g_qBytes + e.size <= QUEUE_BYTES) { g_q[g_qn++] = e; g_qBytes += e.size; return true; }
    }
    e.free();
    return false;
}

void before(fs::Node* f) {
    if (!g_home[0]) return;
    u64 n = fs::sizeOf(f);
    if (!n || n > (g_onDisk ? MAX_DISK : MAX_RAM)) return;
    char path[PATH_CAP];
    fs::pathOf(f, path, sizeof(path));
    if (!vers::wanted(path, g_home)) return;
    u64 h = vers::hashOf(path, strlen(path)), now = wm::nowMs();
    Seen* slot = &g_seen[h % RECENT];
    if (slot->path == h && slot->at && now - slot->at < REST_MS) return;
    char* data = static_cast<char*>(heap::kmalloc(n));
    if (!data) return;
    if (fs::readAt(f, 0, data, n) != (i64)n) { heap::kfree(data); return; }
    if (push({ E_KEEP, dup(path), nullptr, data, n, f->mtime, 0 })) *slot = { h, now ? now : 1 };
}
void moved(const char* from, const char* to) {
    if (g_home[0] && vers::under(from, g_home) && vers::wanted(to, g_home)) push({ E_MOVED, dup(from), dup(to), nullptr, 0, 0, 0 });
}
// Из Корзины стёрли насовсем: история файла уходит вместе с ним.
void removed(fs::Node* n) {
    if (!g_home[0] || !n->parent || strcmp(n->parent->name, ".корзина")) return;
    char was[PATH_CAP];
    if (trashOrigin(n->name, was, sizeof(was))) push({ E_GONE, dup(was), nullptr, nullptr, 0, 0, 0 });
}
constexpr fs::Keeper KEEPER = { before, moved, removed };

// ---- список ----
struct File { u32 id; u64 hash; char* path; };             // path nullptr - запись свободна
struct Ver { u32 id, stamp; u64 size; };
Mutex g_lock;                                              // берётся до замка дерева, никогда после
Vec<File> g_files;
Vec<Ver> g_vers;
char g_of[256] = "";                                       // чей список загружен
bool g_indexDirty = false;
u32 g_nextId = 1;
u64 g_trimAt = 0;

File* fileOf(const char* path) { for (u64 i = 0; i < g_files.size(); ++i) if (g_files[i].path && !strcmp(g_files[i].path, path)) return &g_files[i]; return nullptr; }
fs::Node* dirNode(bool create) {
    fs::Node* h = fs::lookup(g_of, nullptr);
    fs::Node* d = h ? fs::find(h, DIR) : nullptr;
    if (!d && h && create) { d = fs::mkdir(h, DIR); if (d) d->flags |= fs::NF_HIDDEN; }
    return d;
}
fs::Node* verNode(const Ver& v) {
    char nm[32];
    vers::fileName(nm, v.id, v.stamp);
    fs::Node* d = dirNode(false);
    return d ? fs::find(d, nm) : nullptr;
}

void unload() {
    for (u64 i = 0; i < g_files.size(); ++i) if (g_files[i].path) heap::kfree(g_files[i].path);
    g_files.clear(); g_vers.clear();
    g_of[0] = 0; g_nextId = 1; g_indexDirty = false;
}
void load(const char* home) {
    unload();
    scopy(g_of, home, sizeof(g_of));
    MutexGuard t(fs::treeLock());
    fs::Node* d = dirNode(false);
    if (!d) return;
    fs::list(d);
    int len = 0;
    fs::Node* f = fs::find(d, INDEX);
    char* text = f ? readAll(f, &len) : nullptr;
    if (text) {
        const char *s = text, *end = text + len;
        vers::Line l;
        while (vers::readLine(s, end, l)) {
            if (!l.id) continue;
            char* p = static_cast<char*>(heap::kmalloc((u64)l.pathLen + 1));
            if (!p) break;
            memcpy(p, l.path, (u64)l.pathLen); p[l.pathLen] = 0;
            g_files.push({ l.id, l.hash, p });
            if (l.id >= g_nextId) g_nextId = l.id + 1;
        }
        freeBytes(text);
    }
    for (fs::Node* c = d->firstChild; c; c = c->nextSibling) {
        u32 id, stamp;
        if (c->isDir || !vers::parseName(c->name, id, stamp)) continue;
        g_vers.push({ id, stamp, fs::sizeOf(c) });
        if (id >= g_nextId) g_nextId = id + 1;             // версия без строки в списке: номер не занимать
    }
}
void saveIndex() {
    doc::Text out;
    char line[PATH_CAP + 32];
    for (u64 i = 0; i < g_files.size(); ++i) if (g_files[i].path) out.append(line, (u64)vers::writeLine(line, g_files[i].id, g_files[i].hash, g_files[i].path));
    MutexGuard t(fs::treeLock());
    fs::Node* d = dirNode(true);
    fs::Node* f = d ? fs::createFile(d, INDEX) : nullptr;
    if (f && fs::writeLater(f, out.size() ? out.data() : "", out.size())) g_indexDirty = false;
}

bool eraseNode(const Ver& v, bool wipe = false) {
    // Дописать до замка дерева: поток записи берёт свой замок раньше него, наоборот - встали бы оба.
    if (wipe) { fs::Node* w; { MutexGuard t(fs::treeLock()); w = verNode(v); } if (w) fs::flushFile(w); }
    MutexGuard t(fs::treeLock());
    fs::Node* n = verNode(v);
    if (!n) return true;
    if (wipe && n->ext) fs::wipeFile(n);
    return fs::remove(n);
}
void eraseAt(u64 i, bool wipe = false) {
    eraseNode(g_vers[i], wipe);
    g_vers[i] = g_vers[g_vers.size() - 1];
    g_vers.cut(g_vers.size() - 1);
}
void eraseFile(File& f, bool wipe) {
    for (u64 i = g_vers.size(); i-- > 0;) if (g_vers[i].id == f.id) eraseAt(i, wipe);
    heap::kfree(f.path);
    f.path = nullptr;
    g_indexDirty = true;
}

// Версии одного файла от новых к старым.
int stampsOf(u32 id, u32* t, int max) {
    int n = 0;
    for (u64 i = 0; i < g_vers.size(); ++i) {
        if (g_vers[i].id != id) continue;
        int k = n < max ? n++ : max;
        if (k == max) { if (g_vers[i].stamp <= t[max - 1]) continue; k = max - 1; }
        while (k && t[k - 1] < g_vers[i].stamp) { t[k] = t[k - 1]; --k; }
        t[k] = g_vers[i].stamp;
    }
    return n;
}
void dropVer(u32 id, u32 stamp) { for (u64 i = 0; i < g_vers.size(); ++i) if (g_vers[i].id == id && g_vers[i].stamp == stamp) { eraseAt(i); return; } }

void thinOne(u32 id) {
    u32 t[PER_FILE + 4];
    bool keep[PER_FILE + 4];
    int n = stampsOf(id, t, PER_FILE + 4);
    backup::thin(t, n, fs::nowStamp(), KEEP, 4, keep);
    for (int i = 0; i < n; ++i) if (!keep[i] || i >= PER_FILE) dropVer(id, t[i]);
}
void trimAll() {
    u32 now = fs::nowStamp();
    for (u64 i = 0; i < g_files.size(); ++i) {
        File& f = g_files[i];
        if (!f.path) continue;
        thinOne(f.id);
        u32 t[1];
        int n = stampsOf(f.id, t, 1);
        // Полгода без правок: последняя версия тоже больше не нужна.
        if (!n || (now > t[0] && now - t[0] > 180 * backup::DAY)) eraseFile(f, false);
    }
    u64 cap = CAP_RAM;
    if (g_onDisk) { cap = mount::homeFreeBytes() / 10; if (cap > CAP_DISK) cap = CAP_DISK; }
    u64 sum = 0;
    for (u64 i = 0; i < g_vers.size(); ++i) sum += g_vers[i].size;
    while (sum > cap && g_vers.size()) {
        u64 old = 0;
        for (u64 i = 1; i < g_vers.size(); ++i) if (g_vers[i].stamp < g_vers[old].stamp) old = i;
        sum -= g_vers[old].size;
        eraseAt(old);
    }
}

// ---- поток ----
void onKeep(Event& e) {
    u64 h = vers::hashOf(e.data, e.size);
    File* f = fileOf(e.path);
    if (f && f->hash == h) return;                         // сохранили то же самое
    if (!f) {
        if (g_files.size() >= MAX_FILES) return;
        char* p = dup(e.path);
        if (!p || !g_files.push({ g_nextId, h, p })) { if (p) heap::kfree(p); return; }
        ++g_nextId;
        f = &g_files[g_files.size() - 1];
    }
    u32 stamp = e.stamp ? e.stamp : fs::nowStamp();
    char nm[32];
    vers::fileName(nm, f->id, stamp);
    {
        MutexGuard t(fs::treeLock());
        fs::Node* d = dirNode(true);
        if (!d || fs::find(d, nm)) return;
        fs::Node* v = fs::createFile(d, nm);
        if (!v) return;
        if (!fs::writeLater(v, e.data, e.size)) { fs::remove(v); return; }
    }
    f->hash = h;
    g_vers.push({ f->id, stamp, e.size });
    g_indexDirty = true;
    thinOne(f->id);
}
bool exists(const char* p) { return fs::lookup(p, nullptr) != nullptr; }
void onMoved(Event& e) {
    // На старом месте уже новый файл: программа сохраняла через временный, история остаётся.
    if (exists(e.path) || !exists(e.to)) return;
    char to[PATH_CAP];
    for (u64 i = 0; i < g_files.size(); ++i) {
        File& f = g_files[i];
        if (!f.path || !vers::under(f.path, e.path) || !vers::rebase(f.path, e.path, e.to, to, sizeof(to))) continue;
        if (File* was = fileOf(to)) if (was != &f) eraseFile(*was, false);
        if (char* p = dup(to)) { heap::kfree(f.path); f.path = p; g_indexDirty = true; }
    }
}
void forgetLocked(const char* path, bool wipe) {
    for (u64 i = 0; i < g_files.size(); ++i) if (g_files[i].path && vers::under(g_files[i].path, path)) eraseFile(g_files[i], wipe);
}

bool take(Event& e) {
    Guard g(g_qLock);
    if (!g_qn || wm::nowMs() - g_q[0].at < (g_q[0].what == E_KEEP ? 0 : EVENT_AGE_MS)) return false;
    e = g_q[0];
    for (int i = 1; i < g_qn; ++i) g_q[i - 1] = g_q[i];
    --g_qn;
    g_qBytes -= e.size;
    return true;
}
[[noreturn]] void worker() {
    for (;;) {
        char home[256];
        { MutexGuard t(fs::treeLock()); scopy(home, g_home, sizeof(home)); }
        {
            MutexGuard g(g_lock);
            if (strcmp(home, g_of)) { if (g_indexDirty && g_of[0]) saveIndex(); if (home[0]) load(home); else unload(); g_trimAt = 0; }
            Event e;
            while (take(e)) {
                // Событие прошлого пользователя в чужой список не попадёт.
                if (g_of[0] && e.path && vers::under(e.path, g_of)) {
                    if (e.what == E_KEEP && e.data) onKeep(e);
                    else if (e.what == E_MOVED && e.to) onMoved(e);
                    else if (e.what == E_GONE && !exists(e.path)) forgetLocked(e.path, false);
                }
                e.free();
            }
            if (g_of[0] && (!g_trimAt || wm::nowMs() - g_trimAt > TRIM_MS)) { g_trimAt = wm::nowMs(); trimAll(); }
            if (g_of[0] && g_indexDirty) saveIndex();
        }
        sched::nap(400);
    }
}
}

void tick() {
    static u64 last = 0;
    static int tid = -1;
    u64 now = wm::nowMs();
    if (last && now - last < 1000) return;
    last = now;
    const char* home = cfgInt("versions.on", 1) ? shell::userHome() : "";
    if (!strncmp(home, "/home/", 6) ? false : home[0]) home = "";              // root и гость
    if (tid < 0) {
        if (!home[0]) return;
        tid = sched::create(worker, 96 * 1024);
        if (tid < 0) return;
        sched::setName(tid, "Прежние версии");
        fs::setKeeper(&KEEPER);
    }
    if (!strcmp(home, g_home)) return;
    MutexGuard t(fs::treeLock());
    g_onDisk = mount::homeOnDisk();
    scopy(g_home, home, sizeof(g_home));
}

bool covers(const char* path) { return g_home[0] && vers::wanted(path, g_home); }
int list(const char* path, Item* out, int max) {
    MutexGuard g(g_lock);
    File* f = fileOf(path);
    if (!f) return 0;
    u32 t[PER_FILE + 4];
    int n = stampsOf(f->id, t, max < PER_FILE + 4 ? max : PER_FILE + 4);
    for (int i = 0; i < n; ++i) {
        out[i] = { t[i], 0 };
        for (u64 k = 0; k < g_vers.size(); ++k) if (g_vers[k].id == f->id && g_vers[k].stamp == t[i]) out[i].size = g_vers[k].size;
    }
    return n;
}
char* read(const char* path, u32 stamp, u64& n) {
    MutexGuard g(g_lock);
    File* f = fileOf(path);
    n = 0;
    if (!f) return nullptr;
    MutexGuard t(fs::treeLock());
    fs::Node* v = verNode({ f->id, stamp, 0 });
    if (!v) return nullptr;
    u64 size = fs::sizeOf(v);
    char* b = static_cast<char*>(allocBytes(size + 1));
    if (!b) return nullptr;
    if (fs::readAt(v, 0, b, size) != (i64)size) { freeBytes(b); return nullptr; }
    b[size] = 0;
    n = size;
    return b;
}
bool drop(const char* path, u32 stamp) {
    MutexGuard g(g_lock);
    File* f = fileOf(path);
    if (!f) return false;
    dropVer(f->id, stamp);
    u32 t[1];
    if (!stampsOf(f->id, t, 1)) eraseFile(*f, false);
    return true;
}
void forget(const char* path, bool wipe) {
    // Содержимое могло ещё стоять в очереди.
    {
        Guard q(g_qLock);
        for (int i = 0; i < g_qn; ++i)
            if (g_q[i].what == E_KEEP && g_q[i].path && vers::under(g_q[i].path, path)) { if (wipe && g_q[i].data) memset(g_q[i].data, 0, g_q[i].size); g_q[i].what = E_GONE; }
    }
    MutexGuard g(g_lock);
    forgetLocked(path, wipe);
}
void usage(u64& bytes, u32& files, u32& count) {
    MutexGuard g(g_lock);
    bytes = 0; files = 0; count = (u32)g_vers.size();
    for (u64 i = 0; i < g_vers.size(); ++i) bytes += g_vers[i].size;
    for (u64 i = 0; i < g_files.size(); ++i) files += g_files[i].path != nullptr;
}
void clearAll() {
    MutexGuard g(g_lock);
    for (u64 i = 0; i < g_files.size(); ++i) if (g_files[i].path) eraseFile(g_files[i], false);
    while (g_vers.size()) eraseAt(g_vers.size() - 1);
}
}
