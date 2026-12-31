// ЫвакОС - подключение томов (см. mount.hpp) и чтение файлов с них (ramfs.hpp).
#include "mount.hpp"
#include "../drivers/blk.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"
#include "../lib/new.hpp"
#include "procfs.hpp"
#include "packvol.hpp"
#include "ext.hpp"
#include "writeback.hpp"

namespace yvak::mount {
using namespace yvak;
using fs::Node;
using fs::Ext;

namespace {
Mounted g_m[MAX_MOUNTS];
// Чужие диски (btrfs, ext, NTFS...) только читаются, и читаются под своим замком, а не под
// общим treeLock: обход музыки на жёстком диске держал общий по три секунды, и стол стоял.
// Порядок: сначала treeLock, потом замок тома; наоборот брать нельзя.
Mutex g_volLock[MAX_MOUNTS];
Mutex* readOnlyLock(const vol::Volume* v) {
    for (int i = 0; i < MAX_MOUNTS; ++i) if (g_m[i].used && g_m[i].v == v) return g_m[i].v->writable() && !g_m[i].remote ? nullptr : &g_volLock[i];
    return nullptr;
}
Node* g_disks = nullptr;
char g_lastAdded[64];

int g_homeDev = -1, g_homePart = -1;
volatile u32 g_changes = 0;
vol::Volume* g_homeVol = nullptr;
Node* g_homeNode = nullptr;

struct Ejected { int dev; u32 gen; int part; };
Ejected g_ej[16];
int g_nej = 0;

Ext* newExt(vol::Volume* v, u64 loc, u64 size) {
    Ext* e = static_cast<Ext*>(heap::kmalloc(sizeof(Ext)));
    if (!e) return nullptr;
    e->v = v; e->loc = loc; e->size = size; e->cur = vol::Cursor{}; e->listed = false; e->slot = 0;
    return e;
}

void fitName(const char* in, char* out) {
    int n = (int)strlen(in);
    if (n <= fs::NAME_MAX) { memcpy(out, in, (u64)n + 1); return; }
    int dot = -1;
    for (int i = n - 1; i > 0 && i > n - 12; --i) if (in[i] == '.') { dot = i; break; }
    int extLen = dot >= 0 ? n - dot : 0;
    int keep = fs::NAME_MAX - extLen - 3;
    while (keep > 0 && (static_cast<u8>(in[keep]) & 0xC0) == 0x80) --keep;
    memcpy(out, in, (u64)keep);
    out[keep] = (char)0xE2; out[keep + 1] = (char)0x80; out[keep + 2] = (char)0xA6;
    memcpy(out + keep + 3, in + n - extLen, (u64)extLen + 1);
}

// Имена папки, которую читаем: сравнивать каждое новое со всеми прежними - секунды под
// общим замком на папке в тысячи файлов. Хеш встретился - тогда сравниваем по-настоящему.
class Names {
public:
    ~Names() { if (t_) heap::kfree(t_); }
    Names() = default;
    Names(const Names&) = delete;
    Names& operator=(const Names&) = delete;
    bool seen(const char* s) {
        if (n_ * 2 >= cap_ && !grow()) return true;
        u32 h = 2166136261u;
        for (; *s; ++s) h = (h ^ static_cast<u8>(*s)) * 16777619u;
        if (!h) h = 1;
        return !put(t_, cap_, h) || (++n_, false);
    }
private:
    static bool put(u32* t, u32 cap, u32 h) {
        u32 i = h & (cap - 1);
        for (; t[i]; i = (i + 1) & (cap - 1)) if (t[i] == h) return false;
        t[i] = h;
        return true;
    }
    bool grow() {
        const u32 cap = cap_ ? cap_ * 4 : 256;
        u32* t = static_cast<u32*>(heap::kmalloc((u64)cap * sizeof(u32)));
        if (!t) return false;
        memset(t, 0, (u64)cap * sizeof(u32));
        for (u32 i = 0; i < cap_; ++i) if (t_[i]) put(t, cap, t_[i]);
        if (t_) heap::kfree(t_);
        t_ = t; cap_ = cap;
        return true;
    }
    u32* t_ = nullptr;
    u32 cap_ = 0, n_ = 0;
};

struct ListCtx {
    ListCtx(Node* d, vol::Volume* vol) : dir(d), v(vol) { for (Node* k = d->firstChild; k; k = k->nextSibling) { names.seen(k->name); last = k; } }
    Node* dir;
    vol::Volume* v;
    Node* last = nullptr;
    Names names;
};

bool onEntry(void* c, const vol::Entry& e) {
    ListCtx* x = static_cast<ListCtx*>(c);
    char nm[fs::NAME_MAX + 1];
    fitName(e.name, nm);
    if (!nm[0]) return true;

    if (x->names.seen(nm)) for (Node* k = x->dir->firstChild; k; k = k->nextSibling)
        if (!strcmp(k->name, nm)) { int l = (int)strlen(nm); if (l < fs::NAME_MAX - 4) { nm[l] = '~'; nm[l + 1] = '2'; nm[l + 2] = 0; } break; }
    Node* n = fs::attachNode(x->dir, nm, e.dir, x->last);
    if (!n) return false;
    x->last = n;
    n->flags = fs::NF_VOLATILE | fs::NF_EXTERNAL;
    if (e.hidden || !strcmp(e.name, "System Volume Information") || !strcmp(e.name, "$RECYCLE.BIN") || e.name[0] == '.')
        n->flags |= fs::NF_HIDDEN;
    n->mtime = n->ctime = e.mtime ? e.mtime : x->dir->mtime;
    n->ext = newExt(x->v, e.loc, e.size);
    if (!n->ext) return false;
    n->ext->slot = e.slot;
    return true;
}

// Записи каталога чужого диска сначала собираются в память, а в дерево попадают разом.
struct Gather { vol::Entry* e = nullptr; int n = 0, cap = 0; bool ok = true; };
bool onGather(void* c, const vol::Entry& e) {
    Gather& g = *static_cast<Gather*>(c);
    if (g.n == g.cap) {
        int cap = g.cap ? g.cap * 2 : 32;
        auto* p = static_cast<vol::Entry*>(heap::kmalloc((u64)cap * sizeof(vol::Entry)));
        if (!p) return g.ok = false;
        if (g.n) memcpy(p, g.e, (u64)g.n * sizeof(vol::Entry));
        if (g.e) heap::kfree(g.e);
        g.e = p; g.cap = cap;
    }
    g.e[g.n++] = e;
    return true;
}

void killSubtree(Node* n) {
    n->flags |= fs::NF_GONE;
    fs::forgetWrites(n);
    if (n->ext) n->ext->v = nullptr;
    if (n->data) { heap::kfree(n->data); n->data = nullptr; n->size = n->cap = 0; }
    for (Node* c = n->firstChild; c; c = c->nextSibling) killSubtree(c);
}

void unmountAt(int i) {
    Mounted& m = g_m[i];
    if (!m.used) return;
    if (m.root) { killSubtree(m.root); fs::detachNode(m.root); }
    m.v->detached();

    m.used = false;
    m.root = nullptr;
}

bool isEjected(int dev, u32 gen, int part) {
    for (int i = 0; i < g_nej; ++i) if (g_ej[i].dev == dev && g_ej[i].gen == gen && g_ej[i].part == part) return true;
    return false;
}

void uniqueMountName(const char* base, char* out) {
    fs::uniqueName(g_disks, base, nullptr, out, 64);
}
}

Node* disksDir() {
    if (!g_disks) {
        g_disks = fs::find(fs::root(), "media");
        if (!g_disks) { g_disks = fs::attachNode(fs::root(), "media", true); if (g_disks) g_disks->mode = 0755; }
    }
    return g_disks;
}

Node* disksDirIfAny() { return g_disks; }
const char* lastAdded() { return g_lastAdded; }
int count() { return MAX_MOUNTS; }
const Mounted* at(int i) { return i >= 0 && i < MAX_MOUNTS && g_m[i].used ? &g_m[i] : nullptr; }

int find(Node* n) {
    for (; n; n = n->parent)
        if (n->flags & fs::NF_MOUNT)
            for (int i = 0; i < MAX_MOUNTS; ++i) if (g_m[i].used && g_m[i].root == n) return i;
    return -1;
}

int allParts(part::Part* out, int max) {
    int n = 0;
    for (int d = 0; d < blk::MAX_DEV && n < max; ++d) {
        if (!blk::info(d).present) continue;
        n += part::scan(d, out + n, max - n);
    }
    return n;
}

int unreadable() {
    int sys = blk::systemDev(), n = 0;
    for (int d = 0; d < blk::MAX_DEV; ++d) {
        if (d == sys) continue;
        if (!blk::info(d).present) continue;
        bool any = false;
        for (auto& m : g_m) if (m.used && m.dev == d) any = true;
        if (!any) ++n;
    }
    return n;
}

int homeDev() { return g_homeDev; }
u32 changes() { return g_changes; }

void refresh(int* added, int* removed) {
    MutexGuard fsLock_(fs::treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    int na = 0, nr = 0;
    disksDir();

    for (int i = 0; i < MAX_MOUNTS; ++i) {
        if (!g_m[i].used || g_m[i].remote) continue;
        blk::Info inf = blk::info(g_m[i].dev);
        if (!inf.present || inf.gen != g_m[i].gen) { unmountAt(i); ++nr; }
    }

    int sys = blk::systemDev();
    for (int d = 0; d < blk::MAX_DEV; ++d) {
        blk::Info inf = blk::info(d);
        if (!inf.present) continue;
        bool known = false;
        for (auto& m : g_m) if (m.used && m.dev == d && m.gen == inf.gen) known = true;
        if (known) continue;
        part::Part ps[part::MAX_PARTS];
        int np = part::scan(d, ps, part::MAX_PARTS);
        int mountedHere = 0;
        for (int k = 0; k < np; ++k) {
            const part::Part& p = ps[k];
            if (p.yvak) continue;
            if (d == g_homeDev && p.index == g_homePart) continue;
            if (p.esp && d == sys) continue;
            if (!vol::readable(p.fs) || (d == sys && p.fs == vol::FS_ISO)) continue;   // с ISO мы и загрузились
            if (isEjected(d, inf.gen, p.index)) continue;
            int slot = -1;
            for (int i = 0; i < MAX_MOUNTS; ++i) if (!g_m[i].used) { slot = i; break; }
            if (slot < 0) break;
            vol::Volume* v = vol::open(d, p.first, p.count);
            if (!v) continue;
            v->readOnlyMount = p.esp;
            const char* base = v->label[0] ? v->label : inf.kind == blk::K_LOOP ? "Образ" : (inf.kind == blk::K_USB ? "Флешка" : "Диск");
            if (p.esp) base = "EFI";
            char nm[64]; uniqueMountName(base, nm);
            Node* r = fs::attachNode(g_disks, nm, true);
            if (!r) { delete v; continue; }
            r->flags = fs::NF_VOLATILE | fs::NF_EXTERNAL | fs::NF_MOUNT;
            r->uid = r->gid = fs::UID_USER;
            r->ext = newExt(v, v->rootLoc(), v->rootSize());
            Mounted& m = g_m[slot];
            m.used = true; m.v = v; m.root = r; m.dev = d; m.partIndex = p.index; m.gen = inf.gen;
            m.removable = inf.kind == blk::K_USB || inf.kind == blk::K_LOOP;
            m.remote = false;
            memcpy(m.name, nm, 64);
            memcpy(g_lastAdded, nm, 64);
            ++na; ++mountedHere;
        }
        (void)mountedHere;
    }
    if (na || nr) ++g_changes;
    if (added) *added = na;
    if (removed) *removed = nr;
}

namespace {
struct FindCtx { const char* name; bool found; u32 slot; };
bool findEntry(void* c, const vol::Entry& e) {
    FindCtx* f = static_cast<FindCtx*>(c);
    if (!e.dir && !strcmp(e.name, f->name)) { f->found = true; f->slot = e.slot; return false; }
    return true;
}
}

bool homeOnDisk() { return g_homeVol != nullptr; }
const char* homeLabel() { return g_homeVol ? g_homeVol->label : ""; }
int homeFsType() { return g_homeVol ? g_homeVol->type : (int)vol::FS_NONE; }
u64 homeFreeBytes() { return g_homeVol ? g_homeVol->freeBytes() : 0; }
u64 homeTotalBytes() { return g_homeVol ? g_homeVol->totalBytes() : 0; }

bool onHome(Node* n) {
    if (!g_homeNode) return false;
    for (; n; n = n->parent) if (n == g_homeNode) return true;
    return false;
}

bool mountHome() {
    MutexGuard fsLock_(fs::treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (g_homeVol) return true;
    int d = blk::systemDev();
    if (d < 0) { klog::f("дом: системного диска нет\n"); return false; }

    part::Part ps[part::MAX_PARTS];
    int np = part::scan(d, ps, part::MAX_PARTS);
    int best = -1;
    for (int i = 0; i < np; ++i) {
        const part::Part& p = ps[i];
        if (p.esp || p.yvak) continue;
        if (p.fs != vol::FS_FAT12 && p.fs != vol::FS_FAT16 && p.fs != vol::FS_FAT32 && p.fs != vol::FS_EXFAT) continue;
        if (best < 0 || p.count > ps[best].count) best = i;
    }
    if (best < 0) { klog::f("дом: раздела с данными на загрузочном диске нет\n"); return false; }

    vol::Volume* v = vol::open(d, ps[best].first, ps[best].count);
    if (!v) { klog::f("дом: раздел %d не открылся\n", ps[best].index); return false; }
    if (!v->writable()) {
        klog::f("дом: раздел \"%s\" только для чтения\n", v->label);
        delete v;
        return false;
    }

    Node* old = fs::find(fs::root(), "home");
    if (old) fs::rename(old, "home-в-памяти");

    Node* home = fs::attachNode(fs::root(), "home", true);
    if (!home) {
        if (old) fs::rename(old, "home");
        delete v;
        return false;
    }
    home->mode = 0755;
    home->uid = home->gid = fs::UID_USER;
    home->flags = fs::NF_VOLATILE | fs::NF_EXTERNAL | fs::NF_MOUNT;
    home->ext = newExt(v, v->rootLoc(), v->rootSize());
    if (!home->ext) {
        fs::detachNode(home);
        if (old) fs::rename(old, "home");
        delete v;
        return false;
    }

    g_homeVol = v; g_homeDev = d; g_homePart = ps[best].index; g_homeNode = home;
    klog::f("дом: /home на разделе \"%s\", свободно %llu МБ\n", v->label, v->freeBytes() >> 20);

    if (old) {
        int moved = 0, kept = 0, failed = 0;
        for (Node* c = old->firstChild; c; c = c->nextSibling) {
            if (fs::find(home, c->name)) { ++kept; continue; }
            if (fs::copy(c, home, nullptr)) ++moved; else ++failed;
        }
        klog::f("дом: перенесено %d, уже было %d, не вышло %d\n", moved, kept, failed);
        if (!failed) fs::remove(old);
        else klog::f("дом: старое дерево оставил в /home-в-памяти\n");
    }
    return true;
}

namespace {
// Каждая запись открывает раздел EFI заново со своей таблицей FAT. Две сразу заняли бы
// одни и те же кластеры: обновление пишет минутами, а отчёт о загрузке или разрешение
// экрана могут прийти в любую секунду.
Mutex g_espLock;
}

bool saveToBootEsp(const char* name, const char* data, u64 len) {
    MutexGuard espLock_(g_espLock);
    int d = blk::systemDev();
    if (d < 0) return false;
    part::Part ps[part::MAX_PARTS];
    int np = part::scan(d, ps, part::MAX_PARTS);
    for (int i = 0; i < np; ++i) {
        if (!ps[i].esp) continue;
        vol::Volume* v = vol::open(d, ps[i].first, ps[i].count);
        if (!v) continue;
        bool ok = false;
        if (v->writable()) {
            vol::Dir root;
            root.loc = v->rootLoc(); root.size = v->rootSize(); root.root = true;
            FindCtx fc{ name, false, 0 };
            v->list(root.loc, root.size, findEntry, &fc);
            u64 loc = 0, size = 0; u32 slot = fc.slot;
            if (fc.found || v->create(root, name, false, loc, size, slot))
                ok = v->writeFile(root, slot, loc, data, len);
        }
        delete v;
        if (ok) return true;
    }
    return false;
}

namespace {
bool sameName(const char* a, const char* b, int n) {
    for (int i = 0; i < n; ++i) {
        char x = a[i], y = b[i];
        if (x >= 'a' && x <= 'z') x -= 32;
        if (y >= 'a' && y <= 'z') y -= 32;
        if (x != y) return false;
    }
    return !a[n];
}
struct PathCtx { const char* name; int len; bool dir, found; vol::Entry e; };
bool findPart(void* c, const vol::Entry& e) {
    PathCtx* f = static_cast<PathCtx*>(c);
    if (e.dir != f->dir || !sameName(e.name, f->name, f->len)) return true;
    f->found = true; f->e = e;
    return false;
}
// Ищет файл по пути вида "EFI/BOOT/limine.conf", регистр букв не важен.
bool walk(vol::Volume* v, const char* path, vol::Dir& dir, vol::Entry& file) {
    dir = vol::Dir{}; dir.loc = v->rootLoc(); dir.size = v->rootSize(); dir.root = true;
    for (;;) {
        int n = 0; while (path[n] && path[n] != '/') ++n;
        bool last = !path[n];
        PathCtx pc{ path, n, !last, false, {} };
        v->list(dir.loc, dir.size, findPart, &pc);
        if (!pc.found) return false;
        if (last) { file = pc.e; return true; }
        vol::Dir sub; sub.loc = pc.e.loc; sub.size = pc.e.size; sub.root = false;
        sub.parentLoc = dir.loc; sub.parentSize = dir.size; sub.slot = pc.e.slot;
        dir = sub; path += n + 1;
    }
}
template <typename F> bool eachBootEsp(F f) {
    int d = blk::systemDev();
    if (d < 0) return false;
    part::Part ps[part::MAX_PARTS];
    int np = part::scan(d, ps, part::MAX_PARTS);
    bool any = false;
    for (int i = 0; i < np; ++i) {
        if (!ps[i].esp) continue;
        vol::Volume* v = vol::open(d, ps[i].first, ps[i].count);
        if (!v) continue;
        any = f(v) || any;
        delete v;
    }
    return any;
}
}

int readBootEsp(const char* path, char* buf, int cap) {
    int got = -1;
    eachBootEsp([&](vol::Volume* v) {
        vol::Dir dir; vol::Entry e;
        if (got >= 0 || !walk(v, path, dir, e) || e.size >= (u64)cap) return false;
        i64 n = v->read(e.loc, e.size, 0, buf, e.size, nullptr);
        if (n != (i64)e.size) return false;
        buf[n] = 0; got = (int)n;
        return true;
    });
    return got;
}

u8* loadBootEsp(const char* path, u64& size) {
    u8* out = nullptr;
    eachBootEsp([&](vol::Volume* v) {
        vol::Dir dir; vol::Entry e;
        if (out || !walk(v, path, dir, e) || !e.size) return false;
        u8* buf = static_cast<u8*>(heap::kmalloc(e.size));
        if (!buf) return false;
        i64 n = v->read(e.loc, e.size, 0, reinterpret_cast<char*>(buf), e.size, nullptr);
        if (n != (i64)e.size) { heap::kfree(buf); return false; }
        out = buf; size = e.size;
        return true;
    });
    return out;
}

// Таблицы корня читаются долго на медленном диске (IDE на старых ноутбуках: 11 с),
// поэтому читаем без замка дерева: ФС в это время живёт. Под замком дерева только
// привешиваем готовый узел. Свой замок - чтобы два потока не читали одно и то же.
vol::Volume* openPack(bool onHomePart, const char* path) {
    vol::Dir dir; vol::Entry e;
    if (onHomePart) {
        // Свой экземпляр тома: сжатый образ читается без общего замка ФС.
        if (!g_homeVol) return nullptr;
        vol::Volume* v = vol::open(g_homeVol->dev, g_homeVol->first, g_homeVol->count);
        if (!v) return nullptr;
        if (!walk(v, path, dir, e)) { delete v; return nullptr; }
        return packvol::open(v, e.loc, e.size);          // v теперь его, удалит сам
    }
    int d = blk::systemDev();
    if (d < 0) return nullptr;
    part::Part ps[part::MAX_PARTS];
    int np = part::scan(d, ps, part::MAX_PARTS);
    for (int i = 0; i < np; ++i) {
        if (!ps[i].esp) continue;
        vol::Volume* v = vol::open(d, ps[i].first, ps[i].count);
        if (!v) continue;
        if (walk(v, path, dir, e)) return packvol::open(v, e.loc, e.size);
        delete v;
    }
    return nullptr;
}

Node* attachVolume(Node* parent, const char* name, vol::Volume* v) {
    MutexGuard fsLock_(fs::treeLock());
    if (!parent || !v || fs::find(parent, name)) return nullptr;
    Node* n = fs::attachNode(parent, name, true);
    if (!n) return nullptr;
    n->mode = 0755;
    n->flags = fs::NF_VOLATILE | fs::NF_EXTERNAL | fs::NF_MOUNT;
    n->ext = newExt(v, v->rootLoc(), 0);
    if (!n->ext) { fs::detachNode(n); return nullptr; }
    return n;
}

int attachRemote(const char* name, vol::Volume* v) {
    MutexGuard fsLock_(fs::treeLock());
    int i = 0;
    while (i < MAX_MOUNTS && g_m[i].used) ++i;
    if (i == MAX_MOUNTS || !disksDir()) return -1;
    char nm[64]; uniqueMountName(name, nm);
    Node* r = fs::attachNode(g_disks, nm, true);
    if (!r) return -1;
    r->flags = fs::NF_VOLATILE | fs::NF_EXTERNAL | fs::NF_MOUNT;
    r->uid = r->gid = fs::UID_USER;
    r->ext = newExt(v, v->rootLoc(), 0);
    if (!r->ext) { fs::detachNode(r); return -1; }
    Mounted& m = g_m[i];
    m.v = v; m.root = r; m.dev = -1; m.partIndex = -1; m.gen = 0; m.removable = true; m.remote = true;
    memcpy(m.name, nm, 64);
    m.used = true;
    ++g_changes;
    return i;
}

void detachVolume(Node* n) {
    MutexGuard fsLock_(fs::treeLock());
    if (!n) return;
    killSubtree(n);
    fs::detachNode(n);
}

namespace {
// Папка для пути "os/имя": один уровень, при make создаётся.
bool espParent(vol::Volume* v, const char* path, bool make, vol::Dir& dir, const char*& name) {
    dir = vol::Dir{}; dir.loc = v->rootLoc(); dir.size = v->rootSize(); dir.root = true;
    name = path;
    for (;;) {
        int n = 0; while (name[n] && name[n] != '/') ++n;
        if (!name[n]) return true;
        PathCtx pc{ name, n, true, false, {} };
        v->list(dir.loc, dir.size, findPart, &pc);
        if (!pc.found) {
            char part[64];
            if (!make || n >= (int)sizeof(part)) return false;
            memcpy(part, name, (u64)n); part[n] = 0;
            u64 loc = 0, size = 0; u32 slot = 0;
            if (!v->create(dir, part, true, loc, size, slot)) return false;
            pc.e.loc = loc; pc.e.size = size; pc.e.slot = slot;
        }
        vol::Dir sub; sub.loc = pc.e.loc; sub.size = pc.e.size; sub.root = false;
        sub.parentLoc = dir.loc; sub.parentSize = dir.size; sub.slot = pc.e.slot;
        dir = sub; name += n + 1;
    }
}
// Раздел EFI системного диска один; на чужих разметках берём первый записываемый.
template <typename F> bool onBootEsp(F f) {
    bool done = false, ok = false;
    eachBootEsp([&](vol::Volume* v) {
        if (done || !v->writable()) return false;
        done = true; ok = f(v);
        return ok;
    });
    return ok;
}
}

bool espWrite(const char* path, u64 len, vol::ReadFn fn, void* ctx) {
    MutexGuard espLock_(g_espLock);
    return onBootEsp([&](vol::Volume* v) {
        vol::Dir dir; const char* name;
        if (!espParent(v, path, true, dir, name)) return false;
        PathCtx pc{ name, (int)strlen(name), false, false, {} };
        v->list(dir.loc, dir.size, findPart, &pc);
        u64 loc = pc.e.loc, size = 0; u32 slot = pc.e.slot;
        bool fresh = !pc.found;
        if (fresh && !v->create(dir, name, false, loc, size, slot)) return false;
        if (v->writeStream(dir, slot, loc, len, fn, ctx)) return true;
        if (fresh) v->remove(dir, slot);
        return false;
    });
}

bool espRead(const char* path, EspChunk fn, void* ctx) {
    constexpr u64 STEP = 1u << 20;
    u8* buf = static_cast<u8*>(heap::kmalloc(STEP));
    if (!buf) return false;
    MutexGuard espLock_(g_espLock);
    bool ok = onBootEsp([&](vol::Volume* v) {
        vol::Dir dir; vol::Entry e;
        if (!walk(v, path, dir, e)) return false;
        vol::Cursor cur;
        for (u64 off = 0; off < e.size;) {
            u64 n = e.size - off < STEP ? e.size - off : STEP;
            if (v->read(e.loc, e.size, off, buf, n, &cur) != (i64)n || !fn(ctx, buf, n)) return false;
            off += n;
        }
        return true;
    });
    heap::kfree(buf);
    return ok;
}

bool espRemove(const char* path) {
    MutexGuard espLock_(g_espLock);
    return onBootEsp([&](vol::Volume* v) {
        vol::Dir dir; vol::Entry e;
        return walk(v, path, dir, e) && v->remove(dir, e.slot);
    });
}

bool espList(const char* dirName, vol::EntryFn fn, void* ctx) {
    MutexGuard espLock_(g_espLock);
    return onBootEsp([&](vol::Volume* v) {
        vol::Dir dir; const char* rest;
        char path[80];
        int n = 0; while (dirName[n] && n < 76) { path[n] = dirName[n]; ++n; }
        path[n++] = '/'; path[n++] = 'x'; path[n] = 0;
        return espParent(v, path, false, dir, rest) && v->list(dir.loc, dir.size, fn, ctx);
    });
}

u64 espFreeBytes() {
    MutexGuard espLock_(g_espLock);
    u64 n = 0;
    onBootEsp([&](vol::Volume* v) { n = v->freeBytes(); return true; });
    return n;
}

bool rewriteBootEsp(const char* path, const char* data, u64 len) {
    MutexGuard espLock_(g_espLock);
    bool failed = false;
    bool found = eachBootEsp([&](vol::Volume* v) {
        vol::Dir dir; vol::Entry e;
        if (!walk(v, path, dir, e)) return false;
        u64 loc = e.loc;
        if (!v->writable() || !v->writeFile(dir, e.slot, loc, data, len)) failed = true;
        return true;
    });
    return found && !failed;
}

namespace {
char g_image[blk::MAX_DEV - blk::LOOP_BASE][1024];

// Путь ищем заново при каждом чтении: файл образа могли удалить или вынуть его флешку.
bool readImage(int slot, u64 off, void* buf, u64 n) {
    MutexGuard fsLock_(fs::treeLock());
    Node* f = fs::resolve(g_image[slot], nullptr);
    return f && !f->isDir && fs::readAt(f, off, buf, n) == (i64)n;
}
}

bool mountImage(const char* path, char* name, int cap, const char*& err) {
    MutexGuard fsLock_(fs::treeLock());
    Node* f = fs::resolve(path, nullptr);
    if (!f || f->isDir) { err = "нет такого файла"; return false; }
    // Уже открыт - второй раз не подключаем.
    char full[1024]; fs::pathOf(f, full, sizeof(full));
    for (const Mounted& m : g_m)
        if (m.used && m.dev >= blk::LOOP_BASE && m.dev < blk::MAX_DEV && !strcmp(g_image[m.dev - blk::LOOP_BASE], full)) {
            int k = 0; for (; m.name[k] && k < cap - 1; ++k) name[k] = m.name[k];
            name[k] = 0;
            return true;
        }
    int dev = blk::attachLoop(fs::sizeOf(f), f->name, readImage);
    if (dev < 0) { err = "уже открыто четыре образа, отключите один"; return false; }
    fs::pathOf(f, g_image[dev - blk::LOOP_BASE], sizeof(g_image[0]));
    refresh();
    for (const Mounted& m : g_m) {
        if (!m.used || m.dev != dev) continue;
        int k = 0;
        for (; m.name[k] && k < cap - 1; ++k) name[k] = m.name[k];
        name[k] = 0;
        return true;
    }
    blk::detachLoop(dev);
    err = "внутри нет знакомой файловой системы";
    return false;
}

bool eject(int i) {
    fs::flushWrites();
    MutexGuard fsLock_(fs::treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (i < 0 || i >= MAX_MOUNTS || !g_m[i].used) return false;
    if (g_nej < 16 && !g_m[i].remote) g_ej[g_nej++] = { g_m[i].dev, g_m[i].gen, g_m[i].partIndex };
    int dev = g_m[i].dev;
    unmountAt(i);
    ++g_changes;
    bool more = false;
    for (const Mounted& m : g_m) if (m.used && m.dev == dev) more = true;
    if (!more && dev >= 0) blk::detachLoop(dev);        // у настоящих дисков ничего не делает
    return true;
}
}

namespace yvak::fs {
using namespace yvak;

bool gone(Node* n) { return n && (n->flags & NF_GONE); }

namespace { Node* g_closedDir = nullptr; }
void setClosedDir(Node* dir) { g_closedDir = dir; }
bool inClosedDir(Node* n) { return n && g_closedDir && (n == g_closedDir || n->parent == g_closedDir); }

bool readOnly(Node* n) {
    MutexGuard fsLock_(fs::treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!n || (n->flags & NF_GONE) || n == mount::disksDirIfAny() || n == g_closedDir) return true;
    if (n->flags & NF_EXTERNAL) return !n->ext || !n->ext->v || !n->ext->v->writable();
    return false;
}

vol::Dir dirOf(Node* d) {
    vol::Dir r;
    r.loc = d->ext->loc; r.size = d->ext->size;
    r.root = (d->flags & NF_MOUNT) || !d->parent || !d->parent->ext;
    if (!r.root) { r.parentLoc = d->parent->ext->loc; r.parentSize = d->parent->ext->size; r.slot = d->ext->slot; }
    return r;
}

void keepDir(Node* d, const vol::Dir& r) { d->ext->loc = r.loc; d->ext->size = r.size; }

bool sameStore(Node* a, Node* b) {
    MutexGuard fsLock_(fs::treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    bool ea = a->flags & NF_EXTERNAL, eb = b->flags & NF_EXTERNAL;
    if (ea != eb) return false;
    return !ea || (a->ext && b->ext && a->ext->v == b->ext->v);
}

Node* extCreate(Node* dir, const char* name, bool isDir) {
    MutexGuard fsLock_(fs::treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    Ext* de = dir->ext;
    if (!de || !de->v || !list(dir)) return nullptr;
    u64 loc = 0, size = 0; u32 slot = 0;
    vol::Dir dr = dirOf(dir);
    bool ok = de->v->create(dr, name, isDir, loc, size, slot);
    keepDir(dir, dr);
    if (!ok) return nullptr;
    Node* n = attachNode(dir, name, isDir);
    if (!n) return nullptr;
    n->flags = NF_VOLATILE | NF_EXTERNAL;
    n->ext = mount::newExt(de->v, loc, size);
    if (n->ext) { n->ext->slot = slot; n->ext->listed = true; }
    touch(n);
    return n;
}

bool extWrite(Node* f, const char* data, u64 len, bool append) {
    MutexGuard fsLock_(fs::treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    Ext* e = f->ext;
    Node* p = f->parent;
    if (!e || !e->v || !p || !p->ext) return false;
    char* joined = nullptr;
    if (append && sizeOf(f)) {
        if (!load(f)) return false;
        joined = static_cast<char*>(heap::kmalloc(f->size + len + 1));
        if (!joined) return false;
        memcpy(joined, f->data, f->size);
        memcpy(joined + f->size, data, len);
        len += f->size;
        data = joined;
    }
    u64 loc = 0;
    vol::Dir dr = dirOf(p);
    bool ok = e->v->writeFile(dr, e->slot, loc, data, len);
    keepDir(p, dr);
    if (ok) {
        forgetWrites(f);
        e->loc = loc; e->size = len; e->cur = vol::Cursor{};
        if (f->data) { heap::kfree(f->data); f->data = nullptr; f->size = f->cap = 0; }
        if (len <= (1u << 20)) {
            char* c = static_cast<char*>(heap::kmalloc(len + 1));
            if (c) { memcpy(c, data, len); f->data = c; f->size = len; f->cap = len + 1; }
        }
        touch(f);
    }
    if (joined) heap::kfree(joined);
    return ok;
}

bool readNode(void* ctx, u64 off, void* buf, u64 n) { return readAt(static_cast<Node*>(ctx), off, buf, n) == (i64)n; }

bool extWriteFrom(Node* f, Node* src, u64 len) {
    MutexGuard fsLock_(fs::treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    Ext* e = f->ext;
    Node* p = f->parent;
    if (!e || !e->v || !p || !p->ext) return false;
    keepVersion(f);
    u64 loc = 0;
    vol::Dir dr = dirOf(p);
    bool ok = e->v->writeStream(dr, e->slot, loc, len, readNode, src);
    keepDir(p, dr);
    if (!ok) return false;
    forgetWrites(f);
    e->loc = loc; e->size = len; e->cur = vol::Cursor{};
    if (f->data) { heap::kfree(f->data); f->data = nullptr; f->size = f->cap = 0; }
    f->mtime = src->mtime;
    touch(f);
    return true;
}

bool bigBegin(Node* f, u64 len, BigWrite& b) {
    b = BigWrite{};
    vol::Volume* v;
    u64 loc = 0;
    {
        MutexGuard fsLock_(fs::treeLock());
        if (!f || f->isDir || !f->ext || !f->ext->v || !f->parent || !f->parent->ext) return false;
        v = f->ext->v;
        if (v->remote()) {
            vol::Dir dr = dirOf(f->parent);
            if (!v->reserveIn(dr, f->ext->slot, len, loc)) return false;
            b.v = v; b.loc = loc; b.len = len;
            return true;
        }
    }
    // Свой диск: место занимается записью карты, стол её не ждёт.
    if (!v->reserve(len, loc)) return false;
    b.v = v; b.loc = loc; b.len = len;
    return true;
}

bool bigPart(BigWrite& b, u64 off, const void* data, u64 n) {
    auto* v = static_cast<vol::Volume*>(b.v);
    return v && v->writePart(b.loc, off, data, n);
}

bool wipeFile(Node* f) {
    MutexGuard fsLock_(fs::treeLock());
    Ext* e = f && !f->isDir ? f->ext : nullptr;
    if (!e || !e->v || !e->size) return false;
    constexpr u64 STEP = 1 << 20;                        // кратно любому кластеру
    char* zeros = static_cast<char*>(heap::kmalloc(STEP));
    if (!zeros) return false;
    memset(zeros, 0, STEP);
    bool ok = true;
    for (u64 at = 0; ok && at < e->size; at += STEP) ok = e->v->writePart(e->loc, at, zeros, e->size - at < STEP ? e->size - at : STEP);
    heap::kfree(zeros);
    return ok;
}

namespace {
bool commitLocked(Node* f, BigWrite& b) {
    MutexGuard fsLock_(fs::treeLock());
    auto* v = static_cast<vol::Volume*>(b.v);
    Ext* e = f ? f->ext : nullptr;
    Node* p = f ? f->parent : nullptr;
    if (!v || !e || e->v != v || !p || !p->ext) { bigAbort(b); return false; }
    keepVersion(f);
    vol::Dir dr = dirOf(p);
    bool ok = v->commit(dr, e->slot, b.loc, b.len);
    keepDir(p, dr);
    if (!ok) { bigAbort(b); return false; }
    forgetWrites(f);
    e->loc = b.loc; e->size = b.len; e->cur = vol::Cursor{};
    if (f->data) { heap::kfree(f->data); f->data = nullptr; f->size = f->cap = 0; }
    touch(f);
    b = BigWrite{};
    return true;
}
}

bool bigCommit(Node* f, BigWrite& b) {
    auto* v = static_cast<vol::Volume*>(b.v);
    if (!commitLocked(f, b)) return false;
    v->settle();                                         // карта занятого места - уже без общего замка
    return true;
}

void bigAbort(BigWrite& b) {
    auto* v = static_cast<vol::Volume*>(b.v);
    if (v) v->unreserve(b.loc, b.len);
    b = BigWrite{};
}

bool extRemove(Node* n) {
    MutexGuard fsLock_(fs::treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    Ext* e = n->ext;
    Node* p = n->parent;
    if (!e || !e->v || !p || !p->ext || (n->flags & NF_MOUNT)) return false;
    vol::Dir dr = dirOf(p);
    bool ok = e->v->remove(dr, e->slot);
    keepDir(p, dr);
    return ok;
}

bool extRename(Node* n, const char* name) {
    MutexGuard fsLock_(fs::treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    Ext* e = n->ext;
    Node* p = n->parent;
    if (!e || !e->v || !p || !p->ext || (n->flags & NF_MOUNT)) return false;
    u32 slot;
    vol::Dir dr = dirOf(p);
    bool ok = e->v->rename(dr, e->slot, dr, name, slot);
    keepDir(p, dr);
    if (!ok) return false;
    e->slot = slot;
    return true;
}

bool extMove(Node* n, Node* np) {
    MutexGuard fsLock_(fs::treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    Ext* e = n->ext;
    Node* p = n->parent;
    if (!e || !e->v || !p || !p->ext || !np->ext || (n->flags & NF_MOUNT) || !list(np)) return false;
    u32 slot;
    vol::Dir dr = dirOf(p), nd = dirOf(np);
    bool ok = e->v->rename(dr, e->slot, nd, n->name, slot);
    keepDir(p, dr); keepDir(np, nd);
    if (!ok) return false;
    e->slot = slot;
    return true;
}

u64 sizeOf(Node* n) {
    MutexGuard fsLock_(fs::treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!n) return 0;
    if (n->ext && !n->isDir && !n->data) return n->ext->size;
    return n->size;
}

namespace {
constexpr int READING_MAX = 32;
Reading* g_reading[READING_MAX];
}
bool Reading::begin(Node* n) {
    for (int i = 0; i < READING_MAX && slot < 0; ++i) if (!g_reading[i]) { g_reading[i] = this; slot = i; node = n; }
    return slot >= 0;
}
bool Reading::end() {
    if (slot >= 0) g_reading[slot] = nullptr;
    slot = -1;
    return node != nullptr;
}
void nodeFreed(Node* n) { for (Reading* r : g_reading) if (r && r->node == n) r->node = nullptr; }

// Файл тома с записью (exFAT, FAT): читаем без общего замка и проверяем, что под рукой его не
// заменили. SKIP - так не выйдет, читать под замком.
constexpr i64 SKIP = -2;
constexpr int READ_TRIES = 3;
i64 readUnlocked(Node* f, u64 off, void* buf, u64 len) {
    for (int t = 0; t < READ_TRIES; ++t) {
        Reading mark;
        vol::Volume* v;
        vol::Cursor cur;
        u64 loc, size;
        {
            MutexGuard fsLock_(fs::treeLock());
            Ext* e = f->ext;
            if (f->data || !e || !e->v || !e->v->readsUnlocked() || !mark.begin(f)) return SKIP;
            v = e->v; loc = e->loc; size = e->size; cur = e->cur;
        }
        const i64 n = v->read(loc, size, off, buf, len, &cur);
        MutexGuard fsLock_(fs::treeLock());
        if (!mark.end()) return -1;                                  // файл удалили
        Ext* e = f->ext;
        if (f->data || !e || !e->v) return SKIP;
        if (e->v == v && e->loc == loc && e->size == size) { e->cur = cur; return n; }
    }
    return SKIP;
}

bool list(Node* dir) {
    vol::Volume* v = nullptr;
    Mutex* own = nullptr;
    Reading mark;
    u64 loc = 0, size = 0;
    {
        MutexGuard fsLock_(fs::treeLock());   // ФС общая: рабочий стол, Python, программы Linux
        if (!dir || !dir->isDir) return false;
        if (dir->flags & NF_VIRTUAL) { procfs::refresh(dir); return true; }
        Ext* e = dir->ext;
        if (!e || e->listed) return true;
        if (!e->v) return false;
        own = mount::readOnlyLock(e->v);
        if (!own && !(e->v->readsUnlocked() && mark.begin(dir))) {
            e->listed = true;
            mount::ListCtx ctx(dir, e->v);
            return e->v->list(e->loc, e->size, mount::onEntry, &ctx);
        }
        v = e->v; loc = e->loc; size = e->size;
    }
    mount::Gather g;
    bool ok;
    if (own) { MutexGuard volume(*own); ok = v->list(loc, size, mount::onGather, &g) && g.ok; }
    else ok = v->list(loc, size, mount::onGather, &g) && g.ok;
    MutexGuard fsLock_(fs::treeLock());
    if (!own && !mark.end()) { if (g.e) heap::kfree(g.e); return false; }      // папку удалили
    Ext* e = dir->ext;
    // Пока читали, диск могли вынуть, а каталог прочитать кто-то ещё.
    if (e && e->v == v && !e->listed && (ok || !v->remote())) {     // сеть пропала - прочитаем в другой раз
        e->listed = true;
        mount::ListCtx ctx(dir, v);
        for (int i = 0; i < g.n && ok; ++i) ok = mount::onEntry(&ctx, g.e[i]);
    }
    if (g.e) heap::kfree(g.e);
    return ok;
}

bool relist(Node* dir) {
    vol::Volume* v = nullptr;
    Mutex* own = nullptr;
    u64 loc = 0;
    {
        MutexGuard fsLock_(fs::treeLock());
        Ext* e = dir && dir->isDir && !(dir->flags & NF_GONE) ? dir->ext : nullptr;
        if (!e || !e->v || !e->v->remote()) return false;
        if (!e->listed) return list(dir);
        own = mount::readOnlyLock(e->v);
        if (!own) return false;
        v = e->v; loc = e->loc;
    }
    mount::Gather g;
    bool ok;
    { MutexGuard volume(*own); ok = v->list(loc, 0, mount::onGather, &g) && g.ok; }
    MutexGuard fsLock_(fs::treeLock());
    if (ok && dir->ext && dir->ext->v == v) {
        // Номер файла в сетевом томе постоянный: по нему и сверяем.
        for (Node* c = dir->firstChild; c;) {
            Node* next = c->nextSibling;
            vol::Entry* same = nullptr;
            for (int i = 0; i < g.n && !same; ++i) if (c->ext && g.e[i].slot == c->ext->slot && g.e[i].dir == c->isDir) same = &g.e[i];
            if (!same) { mount::killSubtree(c); detachNode(c); }
            else {
                if (!c->isDir && (c->ext->size != same->size || c->mtime != same->mtime)) {
                    forgetWrites(c);
                    c->ext->size = same->size; c->mtime = same->mtime;
                    if (c->data) { heap::kfree(c->data); c->data = nullptr; c->size = c->cap = 0; }
                }
                same->slot = 0;                                          // уже в дереве
            }
            c = next;
        }
        mount::ListCtx ctx(dir, v);
        for (int i = 0; i < g.n; ++i) if (g.e[i].slot) mount::onEntry(&ctx, g.e[i]);
    }
    if (g.e) heap::kfree(g.e);
    return ok;
}

// Корень Linux читается уже без treeLock: раньше каждое чтение WebKit с флешки держало
// общий замок десятки и сотни миллисекунд, а интерфейс ждал его на любом обращении к
// файлам - вставали курсор и часы.
i64 readAt(Node* f, u64 off, void* buf, u64 len) {
    if (f && !f->isDir) { const i64 n = readUnlocked(f, off, buf, len); if (n != SKIP) return n; }
    vol::Volume* v = nullptr;
    Mutex* own = nullptr;
    vol::Cursor* cur = nullptr;
    u64 loc = 0, size = 0;
    {
        MutexGuard fsLock_(fs::treeLock());   // ФС общая: рабочий стол, Python, программы Linux
        if (!f || f->isDir) return -1;
        if (f->data || !f->ext) {
            if (off >= f->size) return 0;
            if (len > f->size - off) len = f->size - off;
            memcpy(buf, f->data + off, len);
            return (i64)len;
        }
        Ext* e = f->ext;
        if (!e->v) return -1;
        own = mount::readOnlyLock(e->v);
        if (!own && !e->v->selfLocked()) return e->v->read(e->loc, e->size, off, buf, len, &e->cur);
        v = e->v; loc = e->loc; size = e->size;
        if (own) cur = &e->cur;          // узлы чужого диска не освобождаются, даже если его вынули
    }
    if (own) { MutexGuard volume(*own); return v->read(loc, size, off, buf, len, cur); }
    return v->read(loc, size, off, buf, len, nullptr);
}

// Прочитать файл с внешнего диска во временный буфер, не оставляя его в узле. Для
// миниатюр: load() держит данные до конца, и папка фотографий съедала бы всю кучу.
// Файл тома с записью целиком в новый буфер. false - читать под замком (или файла уже нет).
bool wholeUnlocked(Node* f, char*& buf, u64& size) {
    {
        MutexGuard fsLock_(fs::treeLock());
        if (!f || f->isDir || f->data || !f->ext || !f->ext->v || !f->ext->v->readsUnlocked() || !f->ext->size) return false;
        size = f->ext->size;
    }
    buf = static_cast<char*>(heap::kmalloc(size + 1));
    if (!buf) return false;
    // Просим на байт больше: если файл за это время вырос, размер не сойдётся.
    if (readUnlocked(f, 0, buf, size + 1) == (i64)size) return true;
    heap::kfree(buf);
    buf = nullptr;
    return false;
}

char* readTemp(Node* f, u64& n) {
    n = 0;
    { char* whole = nullptr; u64 len = 0; if (wholeUnlocked(f, whole, len)) { n = len; return whole; } }
    vol::Volume* v = nullptr;
    Mutex* own = nullptr;
    u64 loc = 0, size = 0;
    {
        MutexGuard fsLock_(fs::treeLock());   // ФС общая: рабочий стол, Python, программы Linux
        if (!f || f->isDir) return nullptr;
        if (f->data) {
            char* b = static_cast<char*>(heap::kmalloc(f->size ? f->size : 1));
            if (b && f->size) memcpy(b, f->data, f->size);
            if (b) n = f->size;
            return b;
        }
        Ext* e = f->ext;
        if (!e || !e->v || !e->size) return nullptr;
        v = e->v; loc = e->loc; size = e->size;
        own = mount::readOnlyLock(v);
        if (!own) {
            char* buf = static_cast<char*>(heap::kmalloc(size));
            if (!buf) return nullptr;
            if (v->read(loc, size, 0, buf, size, &e->cur) != (i64)size) { heap::kfree(buf); return nullptr; }
            n = size;
            return buf;
        }
    }
    char* buf = static_cast<char*>(heap::kmalloc(size));
    if (!buf) return nullptr;
    bool whole;
    { MutexGuard volume(*own); whole = v->read(loc, size, 0, buf, size, nullptr) == (i64)size; }
    if (!whole) { heap::kfree(buf); return nullptr; }
    n = size;
    return buf;
}

// Файл в узел: данные кладём, если за время чтения узел цел и файл тот же.
bool LoadJob::begin(Node* f) {
    Ext* e = f && !f->isDir && !f->data ? f->ext : nullptr;
    if (!e || !e->v || !e->size || !e->v->readsUnlocked() || !mark_.begin(f)) return false;
    v_ = e->v; loc_ = e->loc; size_ = e->size;
    return true;
}
Loaded LoadJob::run() {
    auto* v = static_cast<vol::Volume*>(v_);
    char* buf = static_cast<char*>(heap::kmalloc(size_));
    const bool whole = buf && v->read(loc_, size_, 0, buf, size_, nullptr) == (i64)size_;
    MutexGuard fsLock_(fs::treeLock());
    const bool alive = mark_.end();
    Node* f = mark_.node;
    Ext* e = alive ? f->ext : nullptr;
    if (whole && e && !f->data && e->v == v && e->loc == loc_ && e->size == size_) {
        f->data = buf;
        f->size = f->cap = size_;
        return LOADED;
    }
    if (buf) heap::kfree(buf);
    return !alive ? LOST : f->data ? LOADED : LOCKED_ONLY;      // загрузил кто-то другой - тоже хорошо
}

bool load(Node* f) {
    {
        LoadJob job;
        bool begun;
        { MutexGuard fsLock_(fs::treeLock()); begun = job.begin(f); }
        if (begun) if (const Loaded r = job.run(); r != LOCKED_ONLY) return r == LOADED;
    }
    vol::Volume* v = nullptr;
    Mutex* own = nullptr;
    u64 loc = 0, size = 0;
    {
        MutexGuard fsLock_(fs::treeLock());   // ФС общая: рабочий стол, Python, программы Linux
        if (!f || f->isDir) return false;
        if (f->data || !f->ext) return true;
        Ext* e = f->ext;
        if (!e->v) return false;
        if (!e->size) return true;
        own = mount::readOnlyLock(e->v);
        if (!own && !e->v->selfLocked()) {
            char* buf = static_cast<char*>(heap::kmalloc(e->size));
            if (!buf) return false;
            if (e->v->read(e->loc, e->size, 0, buf, e->size, &e->cur) != (i64)e->size) { heap::kfree(buf); return false; }
            f->data = buf;
            f->size = f->cap = e->size;
            return true;
        }
        v = e->v; loc = e->loc; size = e->size;
    }
    // Корень Linux и чужие диски: читаем без общего замка, в узел кладём под ним. Если за это время
    // файл загрузил кто-то другой, наш буфер лишний.
    char* buf = static_cast<char*>(heap::kmalloc(size));
    if (!buf) return false;
    if (own) own->lock();
    bool whole = v->read(loc, size, 0, buf, size, nullptr) == (i64)size;
    if (own) own->unlock();
    if (!whole) { heap::kfree(buf); return false; }
    MutexGuard fsLock_(fs::treeLock());
    if (f->data) { heap::kfree(buf); return true; }
    f->data = buf;
    f->size = f->cap = size;
    return true;
}
}
