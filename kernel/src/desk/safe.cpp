// ЫвакОС - сейф: папка под паролем (см. safe.hpp).
#include "safe.hpp"
#include "fileutil.hpp"
#include "sealed_file.hpp"
#include "versions.hpp"
#include "../fs/writeback.hpp"
#include "../lib/bundle.hpp"
#include "../lib/klog.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include "../sched/sched.hpp"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

constexpr int MAX_SAFES = 8, NAME_CAP = 256, FILE_CAP = 512, PASS_CAP = 256;
constexpr u32 TICK_MS = 200, QUIET_MS = 4000, RETRY_MS = 60000;
constexpr const char* HOLDER = "/media/Сейфы";

struct Safe {
    fs::Node* root = nullptr;
    char file[FILE_CAP] = {};
    SealKey key;
    u64 seen = 0, saved = 0, changedAt = 0;      // подпись содержимого: на прошлом тике и в файле
    u32 savedStamp = 0;
    u64 retryAt = 0;
};
Safe g_safe[MAX_SAFES];
Mutex g_lock;                                    // содержимое g_safe и сама работа
u32 g_sig = 1;

struct Job { bool ready = false; SafeOp op = SAFE_OPEN; char path[FILE_CAP] = {}, pass[PASS_CAP] = {}; };
Job g_job;
SafeState g_state;

u64 now() { return wm::nowMs(); }

struct Mem {                                     // секрет: затирается перед возвратом
    u8* p; u64 n;
    explicit Mem(u64 size) : p(static_cast<u8*>(allocBytes(size + 1))), n(size + 1) {}
    ~Mem() { freeSecret(p, n); }
    Mem(const Mem&) = delete;
    Mem& operator=(const Mem&) = delete;
};

char* lastSlash(char* s) {
    char* at = nullptr;
    for (; *s; ++s) if (*s == '/') at = s;
    return at;
}

// ---- дерево <-> кусок памяти ----
bool pack(fs::Node* dir, bundle::Writer& w, char* path, int len) {
    fs::list(dir);
    for (fs::Node* c = dir->firstChild; c; c = c->nextSibling) {
        int l = len;
        if (l) path[l++] = '/';
        int nl = (int)strlen(c->name);
        if (l + nl >= bundle::PATH_CAP) return false;
        memcpy(path + l, c->name, (u64)nl + 1);
        l += nl;
        if (c->isDir) {
            w.put(bundle::IS_DIR, path, c->mode & 0777, c->mtime, 0);
            if (!pack(c, w, path, l)) return false;
            continue;
        }
        u64 size = fs::sizeOf(c);
        u8* to = w.put(bundle::IS_FILE, path, c->mode & 0777, c->mtime, size);
        if (!w.out || !size) continue;
        if (!to) return false;
        if (c->data) memcpy(to, c->data, size);
        else if (fs::readAt(c, 0, to, size) != (i64)size) return false;
    }
    return true;
}
bool packAll(fs::Node* dir, bundle::Writer& w) {
    char* path = static_cast<char*>(heap::kmalloc(bundle::PATH_CAP));
    if (!path) return false;
    path[0] = 0;
    bool ok = pack(dir, w, path, 0);
    heap::kfree(path);
    w.end();
    return ok && !w.full;
}
const char* unpack(fs::Node* root, const u8* d, u64 n) {
    bundle::Reader r(d, n);
    auto* e = static_cast<bundle::Entry*>(heap::kmalloc(sizeof(bundle::Entry)));
    if (!e) return "Не хватило памяти.";
    const char* why = nullptr;
    for (;;) {
        bundle::Step s = r.next(*e);
        if (s == bundle::DONE) break;
        if (s == bundle::BROKEN) { why = "Содержимое сейфа повреждено."; break; }
        char* name = e->path;
        fs::Node* dir = root;
        if (char* cut = lastSlash(e->path)) { *cut = 0; name = cut + 1; dir = fs::lookup(e->path, root); }
        fs::Node* f = !dir ? nullptr : e->kind == bundle::IS_DIR ? fs::mkdir(dir, name) : fs::createFile(dir, name);
        if (!f || (e->kind == bundle::IS_FILE && e->size && !fs::write(f, reinterpret_cast<const char*>(e->data), e->size, false))) {
            why = "Не хватило памяти."; break;
        }
        f->mode = (u16)((f->mode & ~0777) | (e->mode & 0777));
        f->mtime = e->mtime;
    }
    heap::kfree(e);
    return why;
}

u64 mix(u64 h, u64 v) { return (h ^ v) * 1099511628211ull; }
u64 signature(fs::Node* d, u32& newest) {
    u64 h = 1469598103934665603ull;
    for (fs::Node* c = d->firstChild; c; c = c->nextSibling) {
        for (const char* s = c->name; *s; ++s) h = mix(h, (u8)*s);
        h = mix(mix(mix(h, c->size), c->mtime), (u64)c->isDir);
        if (c->mtime > newest) newest = c->mtime;
        if (c->isDir) h = mix(h, signature(c, newest));
    }
    return h;
}

// Узлы остаются в памяти помеченными: на них ещё смотрят окна, как после вынутой флешки.
void wipeTree(fs::Node* d) {
    for (fs::Node* c = d->firstChild; c; c = c->nextSibling) {
        if (c->isDir) wipeTree(c);
        else if (c->data) {
            sealed::wipe(c->data, c->size);
            if (!(c->flags & fs::NF_BORROWED)) heap::kfree(c->data);
            c->data = nullptr; c->size = c->cap = 0;
        }
        c->flags |= fs::NF_GONE;
    }
    d->flags |= fs::NF_GONE;
}

fs::Node* holder() {
    MutexGuard g(fs::treeLock());
    if (fs::Node* h = fs::lookup(HOLDER, nullptr)) return h;
    fs::Node* media = fs::mkdirs("/media");
    fs::Node* h = media ? fs::attachNode(media, "Сейфы", true) : nullptr;
    if (!h) return nullptr;
    h->flags |= fs::NF_VOLATILE;
    h->mode = 0555; h->uid = h->gid = fs::UID_ROOT;
    // Программа, дописавшая файл в уже закрытый сейф, получит отказ, а не папку с его именем.
    fs::setClosedDir(h);
    return h;
}

void baseName(const char* path, char* out, int cap) {
    const char* b = path;
    for (const char* s = path; *s; ++s) if (*s == '/') b = s + 1;
    scopy(out, b, cap);
    int n = (int)strlen(out), e = (int)strlen(SAFE_EXT);
    if (n > e && !strcmp(out + n - e, SAFE_EXT)) out[n - e] = 0;
}
// Папка и имя файла по полному пути.
fs::Node* splitFile(const char* path, char* name, int cap) {
    char dir[FILE_CAP];
    scopy(dir, path, sizeof(dir));
    char* cut = lastSlash(dir);
    if (!cut) return nullptr;
    scopy(name, cut + 1, cap);
    *cut = 0;
    return dir[0] ? fs::lookup(dir, nullptr) : fs::root();
}

// ---- один сейф ----
// Дерево занято, только пока собирается содержимое: шифр и запись идут без него.
const char* store(Safe& s) {
    char name[NAME_CAP];
    fs::Node* dir = splitFile(s.file, name, sizeof(name));
    if (!dir) return "Диск с сейфом не найден.";
    fs::treeLock().lock();
    bundle::Writer count(nullptr, 0);
    const char* why = !packAll(s.root, count) ? "Слишком длинный путь внутри сейфа." :
                      count.at > SAFE_MAX_BYTES ? "В сейфе больше 128 МБ, столько в него не помещается." : nullptr;
    Mem b(why ? 0 : sealed::HEAD + count.at);
    bundle::Writer w(b.p + sealed::HEAD, count.at);
    if (!why && !b.p) why = "Не хватило памяти.";
    if (!why && !packAll(s.root, w)) why = "Файлы сейфа не прочитались.";
    u32 newest = 0, stamp = fs::nowStamp();
    u64 sig = signature(s.root, newest);
    fs::treeLock().unlock();
    if (why) return why;
    if (!sealSave(dir, name, b.p, w.at, s.key)) return "Диск не записал файл сейфа.";
    s.saved = sig;
    s.savedStamp = stamp;
    return nullptr;
}
bool dirty(Safe& s, u64& sig) {
    MutexGuard g(fs::treeLock());
    u32 newest = 0;
    sig = signature(s.root, newest);
    // Время файлов идёт секундами: правка в ту же секунду, что и запись, подписи не изменит.
    return sig != s.saved || newest >= s.savedStamp;
}
void forget(Safe& s) {
    {
        MutexGuard g(fs::treeLock());
        wipeTree(s.root);
        fs::detachNode(s.root);
        s.root->parent = nullptr;
    }
    s.key.forget();
    s = Safe();
    ++g_sig;
}
const char* closeOne(Safe& s) {
    u64 sig;
    if (dirty(s, sig)) if (const char* why = store(s)) return why;
    forget(s);
    return nullptr;
}
const char* attach(const char* file, const u8* d, u64 n, const SealKey& key, char* rootPath, int cap) {
    Safe* s = nullptr;
    for (Safe& x : g_safe) if (!x.root) { s = &x; break; }
    if (!s) return "Открыто слишком много сейфов, закройте лишний.";
    char base[NAME_CAP], name[NAME_CAP];
    baseName(file, base, sizeof(base));
    MutexGuard g(fs::treeLock());
    fs::Node* h = holder();
    if (!h) return "Не хватило памяти.";
    fs::uniqueName(h, base, nullptr, name, sizeof(name));
    fs::Node* root = fs::attachNode(h, name, true);
    if (!root) return "Не хватило памяти.";
    root->flags |= fs::NF_VOLATILE;
    root->mode = 0700; root->uid = root->gid = fs::UID_USER;
    s->root = root;
    scopy(s->file, file, sizeof(s->file));
    s->key = key;
    if (n) if (const char* why = unpack(root, d, n)) { forget(*s); return why; }
    u32 newest = 0;
    s->saved = s->seen = signature(root, newest);
    s->savedStamp = fs::nowStamp() + 1;
    fs::pathOf(root, rootPath, (u64)cap);
    ++g_sig;
    return nullptr;
}

// ---- работа ----
const char* doOpen(const Job& j, char* root, int cap) {
    for (Safe& s : g_safe) if (s.root && !strcmp(s.file, j.path)) { fs::pathOf(s.root, root, (u64)cap); return nullptr; }
    char name[NAME_CAP];
    fs::Node* dir = splitFile(j.path, name, sizeof(name));
    fs::Node* f = dir ? fs::lookup(j.path, nullptr) : nullptr;
    if (f && fs::sizeOf(f) > SAFE_MAX_BYTES + sealed::HEAD) return "Файл слишком большой для сейфа.";
    SealKey key;
    u8* d = nullptr;
    u64 n = 0;
    switch (sealLoad(dir, name, j.pass, key, d, n)) {
        case SEAL_OK: break;
        case SEAL_NONE: return "Файл сейфа не найден.";
        case SEAL_WRONG: return "Пароль не подошёл.";
        case SEAL_BROKEN: return "Это не сейф, или файл повреждён.";
        case SEAL_NOMEM: return "Не хватило памяти.";
    }
    const char* why = attach(j.path, d, n, key, root, cap);
    freeSecret(d, n);
    key.forget();
    return why;
}
const char* doNew(const Job& j, char* root, int cap) {
    if (fs::lookup(j.path, nullptr)) return "Такой файл уже есть.";
    SealKey key;
    if (!sealNew(j.pass, key)) return "Не хватило памяти.";
    const char* why = attach(j.path, nullptr, 0, key, root, cap);
    key.forget();
    if (why) return why;
    for (Safe& s : g_safe) if (s.root && !strcmp(s.file, j.path)) if ((why = store(s))) { forget(s); return why; }
    return nullptr;
}

void sha(const u8* d, u64 n, u8 out[32]) {
    br_sha256_context c;
    br_sha256_init(&c);
    br_sha256_update(&c, d, n);
    br_sha256_out(&c, out);
}
void wipeDisk(fs::Node* d, int& missed) {
    fs::list(d);
    for (fs::Node* c = d->firstChild; c; c = c->nextSibling) {
        if (c->isDir) { wipeDisk(c, missed); continue; }
        if (!c->ext) { if (c->data && !(c->flags & fs::NF_BORROWED)) sealed::wipe(c->data, c->size); }
        else if (fs::sizeOf(c) && !fs::wipeFile(c)) ++missed;
    }
}
// Папка в сейф. Открытые файлы удаляются, только когда шифр прочитан с диска и совпал.
const char* doPack(const Job& j) {
    SealKey key;
    if (!sealNew(j.pass, key)) return "Не хватило памяти.";
    fs::treeLock().lock();
    fs::Node* dir = fs::lookup(j.path, nullptr);
    fs::Node* parent = dir ? dir->parent : nullptr;
    char name[NAME_CAP];
    u32 newest = 0;
    u64 sig = 0;
    bundle::Writer count(nullptr, 0);
    const char* why = !dir || !dir->isDir || !parent ? "Папка не найдена." :
        !fs::canChange(dir, fs::UID_USER) || fs::isAncestor(dir, homeDir()) || fs::isAncestor(dir, trashDir()) || safeOf(dir) >= 0 ? "Эту папку в сейф убрать нельзя." :
        !packAll(dir, count) ? "Слишком длинный путь внутри папки." :
        count.at > SAFE_MAX_BYTES ? "В папке больше 128 МБ, столько в сейф не помещается." : nullptr;
    Mem b(why ? 0 : sealed::HEAD + count.at);
    bundle::Writer w(b.p + sealed::HEAD, count.at);
    if (!why && !b.p) why = "Не хватило памяти.";
    if (!why && !packAll(dir, w)) why = "Файлы папки не прочитались.";
    if (!why) { fs::uniqueName(parent, dir->name, SAFE_EXT, name, sizeof(name)); sig = signature(dir, newest); }
    fs::treeLock().unlock();
    if (!why) {
        u8 want[32], got[32] = {};
        u8* d = nullptr;
        u64 n = 0;
        sha(b.p + sealed::HEAD, w.at, want);
        if (!sealSave(parent, name, b.p, w.at, key)) why = "Диск не записал файл сейфа.";
        else {
            fs::flushWrites();
            if (sealLoad(parent, name, nullptr, key, d, n) == SEAL_OK) { sha(d, n, got); freeSecret(d, n); }
            if (n != w.at || memcmp(want, got, 32)) why = "Сейф не прочитался обратно, папка осталась на месте.";
        }
    }
    key.forget();
    if (why) return why;
    versions::forget(j.path, true);              // прежние версии этих файлов тоже открытые
    MutexGuard g(fs::treeLock());
    if (fs::lookup(j.path, nullptr) != dir || signature(dir, newest) != sig) return "Сейф готов, но папка за это время изменилась и осталась на месте.";
    int missed = 0;
    wipeDisk(dir, missed);
    if (missed) klog::f("сейф: не затёрлось файлов: %d\n", missed);
    if (!fs::remove(dir)) return "Сейф готов, но папка не удалилась: сотрите её сами.";
    return nullptr;
}
const char* doClose(const Job& j) {
    fs::Node* n = fs::lookup(j.path, nullptr);
    int i = safeOf(n);
    return i < 0 ? nullptr : closeOne(g_safe[i]);
}

void runJob() {
    SafeState st;
    {
        MutexGuard g(g_lock);
        const char* why = g_job.op == SAFE_OPEN ? doOpen(g_job, st.root, sizeof(st.root)) :
                          g_job.op == SAFE_NEW ? doNew(g_job, st.root, sizeof(st.root)) :
                          g_job.op == SAFE_PACK ? doPack(g_job) : doClose(g_job);
        st.ok = !why;
        st.why = why ? why : "";
    }
    sealed::wipe(g_job.pass, sizeof(g_job.pass));
    if (g_job.op == SAFE_CLOSE && !st.ok) notify("Сейф не закрылся", st.why, "lock-keyhole", N_ERROR);
    g_state = st;                                // busy снимается последним
    g_job.ready = false;
}
void saveTick() {
    MutexGuard g(g_lock);
    for (Safe& s : g_safe) {
        if (!s.root || now() < s.retryAt) continue;
        u64 sig;
        if (!dirty(s, sig)) { s.changedAt = 0; continue; }
        if (sig != s.seen || !s.changedAt) { s.seen = sig; s.changedAt = now(); continue; }
        if (now() - s.changedAt < QUIET_MS) continue;
        const char* why = store(s);
        s.changedAt = 0;
        if (!why) continue;
        s.retryAt = now() + RETRY_MS;
        notify("Сейф не записался", why, "lock-keyhole", N_ERROR);
    }
}
[[noreturn]] void worker() {
    for (;;) {
        if (g_job.ready) runJob();
        saveTick();
        sched::nap(TICK_MS);
    }
}
}

bool safeStart(SafeOp op, const char* path, const char* pass) {
    static int tid = -1;
    if (g_job.ready) return false;
    if (tid < 0) {
        tid = sched::create(worker, 128 * 1024);
        if (tid < 0) return false;
        sched::setName(tid, "сейф");
    }
    if (strlen(path) >= FILE_CAP || (pass && strlen(pass) >= PASS_CAP)) return false;
    g_job.op = op;
    scopy(g_job.path, path, sizeof(g_job.path));
    scopy(g_job.pass, pass ? pass : "", sizeof(g_job.pass));
    g_state = SafeState();
    g_job.ready = true;
    return true;
}
SafeState safeState() {
    if (!g_job.ready) return g_state;
    SafeState s;
    s.busy = true;
    return s;
}

int safeCount() { int n = 0; for (Safe& s : g_safe) if (s.root) ++n; return n; }
fs::Node* safeRoot(int i) { for (Safe& s : g_safe) if (s.root && !i--) return s.root; return nullptr; }
int safeOf(fs::Node* n) {
    for (; n; n = n->parent) for (int i = 0; i < MAX_SAFES; ++i) if (g_safe[i].root == n) return i;
    return -1;
}
u32 safeSig() { return g_sig; }

void safeCloseAll() {
    if (!safeCount()) return;
    MutexGuard g(g_lock);
    for (Safe& s : g_safe) {
        if (!s.root) continue;
        const char* why = closeOne(s);
        if (why) klog::f("сейф: не закрылся: %s\n", why);
    }
}
}
