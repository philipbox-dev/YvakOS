// ЫвакОС - реализация файловой системы (дерево в ОЗУ + снимки на диске).
#include "../version.hpp"
#include "ramfs.hpp"
#include "filename.hpp"
#include "../drivers/rtc.hpp"
#include "../mem/heap.hpp"
#include "../drivers/blk.hpp"
#include "../drivers/rtc.hpp"
#include "../cpu/pit.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"
#include "../sched/sched.hpp"
#include "procfs.hpp"
#include "writeback.hpp"

namespace yvak::fs {
Mutex g_treeLock;
Mutex& treeLock() { return g_treeLock; }
using yvak::u64;

namespace {
Node* g_root = nullptr;
u64 g_seq = 1;
bool g_quiet = false;
u64 g_savedSeq = 0;
u64 g_lastChangeMs = 0;
u64 g_lastSaveMs = 0;
bool g_lastSaveOk = true;
bool g_loading = false;
int g_creator = -1;

const Keeper* g_keeper = nullptr;

u64 msNow() { u64 hz = pit::hz() ? pit::hz() : 1000; return pit::ticks() * 1000 / hz; }

int strcmpz(const char* a, const char* b) {
    while (*a && (*a == *b)) { ++a; ++b; }
    return (u8)*a - (u8)*b;
}

void strcpyz(char* dst, const char* src, u64 max) {
    u64 i = 0;
    for (; src[i] && i < max - 1; ++i) dst[i] = src[i];
    dst[i] = 0;
}

void bump() {
    if (g_loading) return;
    if (g_quiet) return;
    ++g_seq;
    g_lastChangeMs = msNow();
}

// last - последний ребёнок папки, если известен: иначе его ищут с начала списка.
Node* newNode(const char* name, bool isDir, Node* parent, Node* last = nullptr) {
    auto* n = static_cast<Node*>(heap::kmalloc(sizeof(Node)));
    if (!n) return nullptr;
    strcpyz(n->name, name, NAME_MAX + 1);
    n->isDir = isDir;
    n->flags = 0;
    n->parent = parent;
    n->firstChild = nullptr;
    n->nextSibling = nullptr;
    n->data = nullptr;
    n->size = 0;
    n->cap = 0;
    n->mtime = n->ctime = nowStamp();
    n->ext = nullptr;
    n->mode = isDir ? 0755 : 0644;
    n->uid = n->gid = UID_ROOT;
    if (parent) {
        n->uid = parent->uid; n->gid = parent->gid;
        if (parent->mode & M_STICKY) n->uid = n->gid = UID_USER;
    }
    if (g_creator >= 0) n->uid = n->gid = (u16)g_creator;
    if (parent) {
        if (!parent->firstChild) parent->firstChild = n;
        else {
            Node* c = last && last->parent == parent ? last : parent->firstChild;
            while (c->nextSibling) c = c->nextSibling;
            c->nextSibling = n;
        }
        parent->mtime = n->mtime;
    }
    if (!parent || !(parent->flags & NF_VOLATILE)) bump();
    return n;
}

// Путь узла до и после переезда, для хранителя версий.
struct MoveNote {
    Node* n;
    char* was = nullptr;
    explicit MoveNote(Node* node) : n(node) {
        if (!g_keeper || g_loading) return;
        was = static_cast<char*>(heap::kmalloc(2 * CAP));
        if (was) pathOf(n, was, CAP);
    }
    void done() { if (was) { pathOf(n, was + CAP, CAP); g_keeper->moved(was, was + CAP); } }
    ~MoveNote() { if (was) heap::kfree(was); }
    static constexpr u64 CAP = 1024;
};

void unlink(Node* node) {
    Node* p = node->parent;
    if (!p) return;
    if (p->firstChild == node) p->firstChild = node->nextSibling;
    else for (Node* s = p->firstChild; s; s = s->nextSibling)
             if (s->nextSibling == node) { s->nextSibling = node->nextSibling; break; }
    node->nextSibling = nullptr;
    node->parent = nullptr;
}

void link(Node* node, Node* parent) {
    node->parent = parent;
    node->nextSibling = nullptr;
    if (!parent->firstChild) parent->firstChild = node;
    else {
        Node* c = parent->firstChild;
        while (c->nextSibling) c = c->nextSibling;
        c->nextSibling = node;
    }
}
}

u32 nowStamp() { return (u32)rtc::epoch(); }

Node* attachNode(Node* parent, const char* name, bool isDir, Node* last) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    bool l = g_loading; g_loading = true;
    Node* n = newNode(name, isDir, parent, last);
    g_loading = l;
    return n;
}
void detachNode(Node* n) { unlink(n); bump(); }
u64 changeSeq() { return g_seq; }
void setQuiet(bool on) { g_quiet = on; }
// Тома и /tmp в снимок не входят: их запись снимок не будит. Иначе журнал пишет строку на
// флешку, снимок сохраняется, пишет строку "снимок: запись" - и так каждые 3 с, весь день.
void touch(Node* n) {
    if (!n) { bump(); return; }
    n->mtime = nowStamp();
    if (!(n->flags & NF_VOLATILE)) bump();
}

Node* root() { return g_root; }

void installSystemFiles();

void setCreator(int uid) { g_creator = uid; }
int creator() { return g_creator; }

namespace {
bool inGroup(u16 uid, u16 gid) {
    if (uid == gid) return true;
    return uid == UID_USER && (gid == 27 || gid == 29 || gid == 44 || gid == 100);
}
}

bool permits(Node* n, u16 uid, int bits) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!n) return false;
    u16 m = n->mode;
    if (uid == UID_ROOT) return !(bits & M_X) || n->isDir || (m & 0111);
    int sh = uid == n->uid ? 6 : inGroup(uid, n->gid) ? 3 : 0;
    return ((m >> sh) & bits) == bits;
}

bool canCreateIn(Node* dir, u16 uid) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    return dir && dir->isDir && !readOnly(dir) && !(dir->flags & NF_VIRTUAL) && permits(dir, uid, M_W | M_X);
}

bool canChange(Node* n, u16 uid) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!n || n == g_root || !n->parent || readOnly(n) || inClosedDir(n) || (n->flags & NF_VIRTUAL)) return false;
    Node* p = n->parent;
    if (!permits(p, uid, M_W | M_X)) return false;
    return !(p->mode & M_STICKY) || uid == UID_ROOT || uid == n->uid || uid == p->uid;
}

bool canWrite(Node* f, u16 uid) { return f && !readOnly(f) && permits(f, uid, M_W); }

void modeString(Node* n, char o[11]) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    u16 m = n->mode;
    o[0] = n->isDir ? 'd' : (m & M_TYPE) == M_CHR ? 'c' : (m & M_TYPE) == M_BLK ? 'b' : '-';
    const char* rwx = "rwxrwxrwx";
    for (int i = 0; i < 9; ++i) o[1 + i] = (m >> (8 - i)) & 1 ? rwx[i] : '-';
    if (m & M_STICKY) o[9] = (m & 1) ? 't' : 'T';
    if (m & 04000) o[3] = (m & 0100) ? 's' : 'S';
    if (m & 02000) o[6] = (m & 010) ? 's' : 'S';
    o[10] = 0;
}

void chownTree(Node* n, u16 uid, u16 gid) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!n) return;
    n->uid = uid; n->gid = gid;
    for (Node* c = n->firstChild; c; c = c->nextSibling) chownTree(c, uid, gid);
    bump();
}

void setKeeper(const Keeper* k) { MutexGuard fsLock_(treeLock()); g_keeper = k; }
void keepVersion(Node* f) {
    MutexGuard fsLock_(treeLock());
    if (g_keeper && !g_loading && f && !f->isDir && !(f->flags & (NF_VIRTUAL | NF_GONE))) g_keeper->before(f);
}

Node* find(Node* dir, const char* name) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!dir || !dir->isDir) return nullptr;
    if (dir->flags & NF_VIRTUAL) procfs::lookup(dir, name);
    if (dir->ext) list(dir);
    for (Node* c = dir->firstChild; c; c = c->nextSibling)
        if (strcmpz(c->name, name) == 0) return c;
    return nullptr;
}

Node* resolve(const char* path, Node* cwd) {
    constexpr u64 LOAD_MAX = 16ull << 20;
    LoadJob job;
    {
        MutexGuard fsLock_(treeLock());
        Node* n = lookup(path, cwd);
        if (!n || !n->ext || n->isDir || n->data || sizeOf(n) > LOAD_MAX) return n;
        if (!job.begin(n)) { load(n); return n; }
    }
    // Само содержимое - уже без общего замка: пока оно едет с флешки, стол не должен ждать.
    if (job.run() != LOCKED_ONLY) return job.node();
    MutexGuard fsLock_(treeLock());
    Node* n = lookup(path, cwd);
    if (n && n->ext && !n->isDir && !n->data && sizeOf(n) <= LOAD_MAX) load(n);
    return n;
}

Node* lookup(const char* path, Node* cwd) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!path) return nullptr;
    Node* cur = (path[0] == '/') ? g_root : (cwd ? cwd : g_root);
    char token[NAME_MAX + 1];
    u64 ti = 0;

    auto step = [&](void) -> bool {
        if (ti == 0) return true;
        token[ti] = 0; ti = 0;
        if (strcmpz(token, ".") == 0) return true;
        if (strcmpz(token, "..") == 0) { if (cur->parent) cur = cur->parent; return true; }
        Node* next = find(cur, token);
        if (!next) { cur = nullptr; return false; }
        cur = next;
        return true;
    };

    for (const char* p = path; *p; ++p) {
        if (*p == '/') { if (!step()) return nullptr; }
        else if (ti < NAME_MAX) token[ti++] = *p;
    }
    if (!step()) return nullptr;
    return cur;
}

bool validName(const char* name) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!name || !name[0]) return false;
    if (name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0))) return false;
    int n = 0;
    for (const char* p = name; *p; ++p, ++n) if (*p == '/' || (u8)*p < 32) return false;
    return n <= NAME_MAX;
}

Node* mkdir(Node* dir, const char* name) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!dir || !dir->isDir || readOnly(dir) || (dir->flags & NF_VIRTUAL) || !validName(name) || find(dir, name)) return nullptr;
    if (dir->flags & NF_EXTERNAL) return extCreate(dir, name, true);
    return newNode(name, true, dir);
}

Node* mkdirs(const char* path) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    Node* cur = g_root;
    char token[NAME_MAX + 1];
    int ti = 0;
    for (const char* p = path;; ++p) {
        if (*p == '/' || *p == 0) {
            if (ti) {
                token[ti] = 0; ti = 0;
                Node* nx = find(cur, token);
                if (!nx) nx = mkdir(cur, token);
                if (!nx || !nx->isDir) return nullptr;
                cur = nx;
            }
            if (*p == 0) break;
        } else if (ti < NAME_MAX) token[ti++] = *p;
    }
    return cur;
}

Node* createFile(Node* dir, const char* name) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!dir || !dir->isDir || readOnly(dir) || !validName(name)) return nullptr;
    Node* ex = find(dir, name);
    if (ex) return ex->isDir ? nullptr : ex;
    if (dir->flags & NF_VIRTUAL) return nullptr;
    if (dir->flags & NF_EXTERNAL) return extCreate(dir, name, false);
    return newNode(name, false, dir);
}

bool write(Node* file, const char* data, u64 len, bool append) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!file || file->isDir || readOnly(file)) return false;
    if (file->flags & NF_VIRTUAL) return procfs::write(file, data, len);
    if (!append) keepVersion(file);      // дозапись старого не портит
    if (file->flags & NF_EXTERNAL) return extWrite(file, data, len, append);
    u64 newSize = append ? file->size + len : len;
    if (newSize > file->cap || (!append && file->cap > 4096 && newSize < file->cap / 4)) {
        u64 cap = newSize + newSize / 8 + 64;
        char* buf = static_cast<char*>(heap::kmalloc(cap));
        if (!buf) return false;
        if (append && file->data) memcpy(buf, file->data, file->size);
        if (file->data && !(file->flags & NF_BORROWED)) heap::kfree(file->data);
        file->flags &= (u8)~NF_BORROWED;
        file->data = buf;
        file->cap = cap;
    }
    u64 off = append ? file->size : 0;
    if (len) memcpy(file->data + off, data, len);
    file->size = newSize;
    file->mtime = nowStamp();
    bump();
    return true;
}

bool borrow(Node* file, const char* data, u64 len) {
    MutexGuard fsLock_(treeLock());
    if (!file || file->isDir || (file->flags & (NF_VIRTUAL | NF_EXTERNAL))) return false;
    if (file->data && !(file->flags & NF_BORROWED)) heap::kfree(file->data);
    file->data = const_cast<char*>(data);
    file->size = len;
    file->cap = 0;          // ноль: любая запись пойдёт через новую копию
    file->flags |= NF_BORROWED;
    file->mtime = nowStamp();
    bump();
    return true;
}

Node* writePath(const char* path, const char* data, u64 len) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    int n = (int)strlen(path), slash = -1;
    for (int i = 0; i < n; ++i) if (path[i] == '/') slash = i;
    Node* dir = g_root;
    if (slash > 0) {
        char d[256];
        int k = slash < 255 ? slash : 255;
        memcpy(d, path, (u64)k); d[k] = 0;
        dir = mkdirs(d);
    }
    if (!dir) return nullptr;
    Node* f = createFile(dir, path + slash + 1);
    if (!f) return nullptr;
    return write(f, data, len, false) ? f : nullptr;
}

void freeTree(Node* n) {
    Node* c = n->firstChild;
    while (c) { Node* nx = c->nextSibling; freeTree(c); c = nx; }
    if (n->data && !(n->flags & NF_BORROWED)) heap::kfree(n->data);
    if (n->ext) { nodeFreed(n); forgetWrites(n); heap::kfree(n->ext); }
    heap::kfree(n);
}

bool remove(Node* node) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!node || node == g_root || inClosedDir(node) || readOnly(node) || (node->flags & NF_VIRTUAL)) return false;
    if (g_keeper && !g_loading) g_keeper->removed(node);
    if (node->flags & NF_EXTERNAL) {
        if ((node->flags & NF_MOUNT) || !extRemove(node)) return false;
        if (node->parent) { node->parent->mtime = nowStamp(); unlink(node); }
        freeTree(node);
        bump();
        return true;
    }
    Node* c = node->firstChild;
    while (c) { Node* nx = c->nextSibling; c->parent = nullptr; remove(c); c = nx; }
    if (node->parent) { node->parent->mtime = nowStamp(); unlink(node); }
    if (node->data && !(node->flags & NF_BORROWED)) heap::kfree(node->data);
    heap::kfree(node);
    bump();
    return true;
}

bool rename(Node* node, const char* newName) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!node || node == g_root || inClosedDir(node) || readOnly(node) || (node->flags & NF_VIRTUAL) || !validName(newName)) return false;
    Node* ex = find(node->parent, newName);
    if (ex && ex != node) return false;
    MoveNote note(node);
    if ((node->flags & NF_EXTERNAL) && !extRename(node, newName)) return false;
    strcpyz(node->name, newName, NAME_MAX + 1);
    note.done();
    node->mtime = nowStamp();
    bump();
    return true;
}

bool isAncestor(Node* a, Node* n) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    for (Node* p = n; p; p = p->parent) if (p == a) return true;
    return false;
}

bool move(Node* node, Node* np) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!node || !np || !np->isDir || node == g_root || inClosedDir(node) || readOnly(node) || readOnly(np)) return false;
    if ((node->flags | np->flags) & NF_VIRTUAL) return false;
    if (node->parent == np) return true;
    if (isAncestor(node, np)) return false;
    if (find(np, node->name)) return false;
    if (node->flags & NF_MOUNT) return false;
    if (!sameStore(node, np)) {
        Node* c = copy(node, np, nullptr);
        if (!c) return false;
        return remove(node);
    }
    MoveNote note(node);
    if ((node->flags & NF_EXTERNAL) && !extMove(node, np)) return false;
    unlink(node);
    link(node, np);
    note.done();
    np->mtime = nowStamp();
    bump();
    return true;
}

Node* copy(Node* node, Node* dst, const char* newName) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!node || !dst || !dst->isDir) return nullptr;
    if (node->isDir && isAncestor(node, dst)) return nullptr;
    const char* nm = newName ? newName : node->name;
    if (find(dst, nm)) return nullptr;
    Node* c = node->isDir ? mkdir(dst, nm) : createFile(dst, nm);
    if (!c) return nullptr;
    c->flags = (c->flags & (NF_VOLATILE | NF_EXTERNAL)) | (node->flags & ~(NF_VOLATILE | NF_EXTERNAL | NF_MOUNT | NF_GONE | NF_VIRTUAL | NF_BORROWED));
    if (!(c->flags & NF_EXTERNAL)) c->mode = (u16)((c->mode & ~0777) | (node->mode & 0777));
    bool toDisk = c->flags & NF_EXTERNAL;
    if (!node->isDir) {
        if (node->ext && !node->data) {
            u64 sz = sizeOf(node);
            if (toDisk && sz > (1u << 20)) {
                if (!extWriteFrom(c, node, sz)) { remove(c); return nullptr; }
                return c;
            }
            char* buf = sz ? static_cast<char*>(heap::kmalloc(sz)) : nullptr;
            if (sz && (!buf || readAt(node, 0, buf, sz) != (i64)sz)) { if (buf) heap::kfree(buf); remove(c); return nullptr; }
            if (toDisk) {
                bool ok = write(c, buf ? buf : "", sz, false);
                if (buf) heap::kfree(buf);
                if (!ok) { remove(c); return nullptr; }
                return c;
            }
            if (buf) { c->data = buf; c->size = c->cap = sz; }
            c->mtime = node->mtime;
            bump();
            return c;
        }
        if (!write(c, node->data ? node->data : "", node->size, false) && toDisk) { remove(c); return nullptr; }
        return c;
    }
    if (node->ext) list(node);
    for (Node* ch = node->firstChild; ch; ch = ch->nextSibling)
        if (!copy(ch, c, nullptr)) { remove(c); return nullptr; }   // неполная копия хуже отказа: move() стёр бы исходник
    return c;
}

void uniqueName(Node* dir, const char* base, const char* ext, char* out, int cap) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    // Без отдельного расширения номер вставал в самый конец: "video.mp4 (2)" уже не видео.
    int stem = ext ? nameLength(base) : extensionAt(base);
    if (!ext) ext = base + stem;
    auto build = [&](int n) {
        int k = 0;
        for (int i = 0; i < stem && k < cap - 16; ++i) out[k++] = base[i];
        if (n > 1) {
            out[k++] = ' '; out[k++] = '(';
            char t[8]; int tk = 0; int v = n;
            while (v) { t[tk++] = (char)('0' + v % 10); v /= 10; }
            while (tk) out[k++] = t[--tk];
            out[k++] = ')';
        }
        if (ext) for (const char* p = ext; *p && k < cap - 1; ++p) out[k++] = *p;
        out[k] = 0;
    };
    for (int n = 1; n < 1000; ++n) {
        build(n);
        if (!find(dir, out)) return;
    }
}

void downloadName(Node* dir, const char* name, char* out, int cap) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    char first[NAME_MAX + 1];
    if (wantsDateInName(name)) {
        const rtc::DateTime t = rtc::local();
        stampedName(first, sizeof first, name, t.year, t.month, t.day, t.hour, t.minute);
    } else {
        fitName(first, sizeof first, name);
    }
    fitName(out, cap, first);
    for (int n = 1; n < 1000 && find(dir, out); ++n) numberedName(out, cap, first, n);
}

int childCount(Node* dir) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    int n = 0;
    if (dir) list(dir);
    if (dir) for (Node* c = dir->firstChild; c; c = c->nextSibling) ++n;
    return n;
}

void pathOf(Node* node, char* buf, u64 bufSize) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!node || node == g_root) { strcpyz(buf, "/", bufSize); return; }
    const char* parts[48];
    int n = 0;
    for (Node* c = node; c && c != g_root && n < 48; c = c->parent) parts[n++] = c->name;
    u64 pos = 0;
    for (int i = n - 1; i >= 0; --i) {
        if (pos < bufSize - 1) buf[pos++] = '/';
        for (const char* s = parts[i]; *s && pos < bufSize - 1; ++s) buf[pos++] = *s;
    }
    buf[pos] = 0;
}

namespace {
u8* g_buf = nullptr;
u64 g_pos = 0, g_cap = 0;
bool g_fail = false;

u64  g_baseLba = 0;
u64  g_partSectors = 0;
bool g_mounted = false;
int  g_curSlot = -1;
u64  g_curGen = 0;

void putB(u8 v)   { if (g_pos < g_cap) g_buf[g_pos] = v; else g_fail = true; ++g_pos; }
u8   getB()       { return (g_pos < g_cap) ? g_buf[g_pos++] : (g_fail = true, (u8)0); }
void putU32(u32 v){ putB(v); putB(v >> 8); putB(v >> 16); putB(v >> 24); }
u32  getU32()     { u32 v = getB(); v |= (u32)getB() << 8; v |= (u32)getB() << 16; v |= (u32)getB() << 24; return v; }
void putU16(u16 v){ putB((u8)v); putB((u8)(v >> 8)); }
u16  getU16()     { u16 v = getB(); return (u16)(v | (u16)getB() << 8); }
void putMeta(Node* c) { putB(c->flags); putU16(c->mode); putU16(c->uid); putU16(c->gid); putU32(c->mtime); putU32(c->ctime); }

void putName(const char* n) {
    u8 l = 0; while (n[l]) ++l;
    putB(l);
    for (u8 i = 0; i < l; ++i) putB(n[i]);
}

void serDir(Node* dir) {
    for (Node* c = dir->firstChild; c; c = c->nextSibling) {
        if (c->flags & NF_VOLATILE) continue;
        if (c->isDir) {
            putB(2); putName(c->name); putMeta(c);
            serDir(c);
        } else {
            putB(1); putName(c->name); putMeta(c);
            putU32((u32)c->size);
            if (g_pos + c->size <= g_cap) { memcpy(g_buf + g_pos, c->data, c->size); g_pos += c->size; }
            else { g_fail = true; g_pos += c->size; }
        }
    }
    putB(0);
}

void deserDir(Node* parent, int version) {
    for (;;) {
        u8 t = getB();
        if (g_fail || t == 0) return;
        u8 l = getB();
        char name[NAME_MAX + 1];
        if (l > NAME_MAX) l = NAME_MAX;
        for (u8 i = 0; i < l; ++i) name[i] = (char)getB();
        name[l] = 0;
        u8 flags = 0; u32 mt = 0, ct = 0;
        u16 mode = 0, uid = 0, gid = 0;
        if (version >= 2) flags = getB();
        if (version >= 3) { mode = getU16(); uid = getU16(); gid = getU16(); }
        if (version >= 2) { mt = getU32(); ct = getU32(); }
        auto meta = [&](Node* n) { if (version >= 3) { n->mode = mode; n->uid = uid; n->gid = gid; } };
        if (t == 2) {
            Node* d = find(parent, name);
            if (!d) d = mkdir(parent, name);
            if (!d || !d->isDir) return;
            d->flags = flags;
            meta(d);
            deserDir(d, version);
            if (version >= 2) { d->mtime = mt; d->ctime = ct; }
        } else if (t == 1) {
            u32 sz = getU32();
            Node* f = createFile(parent, name);
            if (g_pos + sz <= g_cap && f) write(f, reinterpret_cast<char*>(g_buf + g_pos), sz, false);
            g_pos += sz;
            if (f) { f->flags = flags; meta(f); if (version >= 2) { f->mtime = mt; f->ctime = ct; } }
        } else return;
    }
}

u32 checksum(const u8* d, u64 n) {
    u32 h = 2166136261u;
    for (u64 i = 0; i < n; ++i) { h ^= d[i]; h *= 16777619u; }
    return h;
}

bool isSystemTop(const char* n) {
    static const char* const S[] = { "bin", "boot", "dev", "etc", "home", "lib", "media", "mnt", "opt", "proc",
                                     "root", "run", "sbin", "srv", "sys", "tmp", "usr", "var" };
    for (const char* x : S) if (!strcmpz(x, n)) return true;
    return false;
}

void fixOwners() {
    for (Node* c = g_root->firstChild; c; c = c->nextSibling) {
        if (!strcmpz(c->name, "home")) { for (Node* h = c->firstChild; h; h = h->nextSibling) chownTree(h, UID_USER, UID_USER); }
        else if (!isSystemTop(c->name)) chownTree(c, UID_USER, UID_USER);
    }
}

u64 slotLba(int slot) { return g_baseLba + (u64)slot * (g_partSectors / 2); }
u64 slotSectors() { return g_partSectors / 2; }

struct Hdr { bool ok; u64 gen; u64 len; u32 sum; int ver; };

Hdr readHdr(int slot) {
    Hdr h{ false, 0, 0, 0, 2 };
    u8 sb[512];
    if (!blk::read((u32)slotLba(slot), sb)) return h;
    if (sb[0] != 'Y' || sb[1] != 'V' || sb[2] != 'K' || (sb[3] != '2' && sb[3] != '3')) return h;
    h.ver = sb[3] - '0';
    u64 gen = 0, len = 0;
    for (int i = 0; i < 8; ++i) { gen |= (u64)sb[8 + i] << (8 * i); len |= (u64)sb[16 + i] << (8 * i); }
    u32 sum = sb[24] | ((u32)sb[25] << 8) | ((u32)sb[26] << 16) | ((u32)sb[27] << 24);
    if (len == 0 || (len + 511) / 512 + 1 > slotSectors()) return h;
    h.ok = true; h.gen = gen; h.len = len; h.sum = sum;
    return h;
}

void clearTree() {
    Node* c = g_root->firstChild;
    while (c) {
        Node* nx = c->nextSibling;
        if ((c->flags & NF_VOLATILE) && c->isDir) { c = nx; continue; }

        if (!(c->flags & NF_VOLATILE) && !c->isDir) remove(c);
        else if (c->isDir) {
            Node* k = c->firstChild;
            bool keep = false;
            while (k) { Node* kn = k->nextSibling; if (k->flags & NF_VOLATILE) keep = true; else remove(k); k = kn; }
            if (!keep) remove(c);
        }
        c = nx;
    }
}

bool loadSlot(int slot, const Hdr& h) {
    u64 sectors = (h.len + 511) / 512;
    u8* buf = static_cast<u8*>(heap::kmalloc(sectors * 512));
    if (!buf) { klog::f("снимок: слот %d, не хватило памяти на %llu байт\n", slot, h.len); return false; }
    bool ok = true;
    u64 failAt = 0;
    for (u64 s = 0; s < sectors && ok; s += 64) {
        u32 n = (u32)((sectors - s) < 64 ? (sectors - s) : 64);
        ok = blk::readMulti((u32)(slotLba(slot) + 1 + s), buf + s * 512, n);
        if (!ok) failAt = slotLba(slot) + 1 + s;
    }
    if (!ok) { klog::f("снимок: слот %d, диск не отдал секторы с %llu\n", slot, failAt); heap::kfree(buf); return false; }
    u32 sum = checksum(buf, h.len);
    if (sum != h.sum) {
        klog::f("снимок: слот %d, сумма %08x, а в заголовке %08x\n", slot, sum, h.sum);
        heap::kfree(buf); return false;
    }
    g_loading = true;
    clearTree();
    g_buf = buf; g_pos = 0; g_cap = h.len; g_fail = false;
    deserDir(g_root, h.ver);
    if (h.ver < 3) fixOwners();
    g_loading = false;
    heap::kfree(buf);
    g_curSlot = slot; g_curGen = h.gen;
    return true;
}

bool loadLegacy() {
    u8 sb[512];
    if (!blk::read((u32)g_baseLba, sb)) return false;
    if (sb[0] != 'Y' || sb[1] != 'V' || sb[2] != 'K' || sb[3] != 'F') return false;
    u32 len = sb[8] | ((u32)sb[9] << 8) | ((u32)sb[10] << 16) | ((u32)sb[11] << 24);
    if (len == 0 || len > 64u * 1024 * 1024) return false;
    u64 sectors = (len + 511) / 512;
    u8* buf = static_cast<u8*>(heap::kmalloc(sectors * 512));
    if (!buf) return false;
    blk::readMulti((u32)(g_baseLba + 1), buf, (u32)sectors);
    g_loading = true;
    clearTree();
    g_buf = buf; g_pos = 0; g_cap = len; g_fail = false;
    deserDir(g_root, 1);
    fixOwners();
    g_loading = false;
    heap::kfree(buf);
    g_curSlot = 0; g_curGen = 0;
    return true;
}
}

bool diskPresent() { return blk::present(); }

namespace {
// Снимок целиком переписывается при любом изменении, а домашняя папка живёт в нём же.
// В журнале с настоящей флешки это было 13 МБ на 12 МБ/с: секунда застывшего
// интерфейса на каждый скачанный файл. Поэтому собираем снимок здесь, это быстро
// и данные не поплывут, а на диск его пишет отдельный поток.
struct SaveJob { u8* buf; u64 len, sectors, seq; };
SaveJob g_job;
volatile bool g_saving = false;
bool g_saverUp = false, g_saverFailed = false;

bool buildSnapshot(SaveJob& j) {
    if (!blk::present() || !g_mounted || g_partSectors < 16) return false;
    Stats st;
    stats(&st);
    u64 cap = st.persistBytes + 4096;
    if (cap > st.persistCap) {
        klog::f("снимок: не влезает, нужно %llu байт, в слоте %llu\n", cap, st.persistCap);
        g_lastSaveOk = false; return false;
    }
    u64 sectorsCap = (cap + 511) / 512;
    u8* buf = static_cast<u8*>(heap::kmalloc(sectorsCap * 512));
    if (!buf) { klog::f("снимок: не хватило памяти на %llu байт\n", sectorsCap * 512); g_lastSaveOk = false; return false; }
    j.seq = g_seq;
    g_buf = buf; g_pos = 0; g_cap = cap; g_fail = false;
    serDir(g_root);
    if (g_fail) { heap::kfree(buf); g_lastSaveOk = false; return false; }
    j.buf = buf;
    j.len = g_pos;
    j.sectors = (j.len + 511) / 512;
    for (u64 k = j.len; k < j.sectors * 512; ++k) buf[k] = 0;
    return true;
}

bool writeSnapshot(SaveJob& j) {
    u8* buf = j.buf;
    u64 len = j.len, sectors = j.sectors;
    int slot = g_curSlot == 0 ? 1 : 0;
    bool ok = true;
    for (u64 s = 0; s < sectors && ok; s += 64) {
        u32 n = (u32)((sectors - s) < 64 ? (sectors - s) : 64);
        ok = blk::writeMulti((u32)(slotLba(slot) + 1 + s), buf + s * 512, n);
    }
    if (ok) {
        u8 sb[512];
        for (int i = 0; i < 512; ++i) sb[i] = 0;
        sb[0] = 'Y'; sb[1] = 'V'; sb[2] = 'K'; sb[3] = '3';
        u64 gen = g_curGen + 1;
        u32 sum = checksum(buf, len);
        for (int i = 0; i < 8; ++i) { sb[8 + i] = (u8)(gen >> (8 * i)); sb[16 + i] = (u8)(len >> (8 * i)); }
        sb[24] = (u8)sum; sb[25] = (u8)(sum >> 8); sb[26] = (u8)(sum >> 16); sb[27] = (u8)(sum >> 24);
        ok = blk::write((u32)slotLba(slot), sb);
        if (ok) {
            g_curSlot = slot; g_curGen = gen;

            if (slot == 1) {
                u8 z[512]; blk::read((u32)g_baseLba, z);
                if (z[0] == 'Y' && z[3] == 'F') { for (int i = 0; i < 4; ++i) z[i] = 0; blk::write((u32)g_baseLba, z); }
            }
        }
    }
    heap::kfree(buf);
    g_lastSaveOk = ok;
    klog::f("снимок: запись в слот %d, %llu байт - %s\n", slot, len, ok ? "ок" : "не вышла");
    if (ok) { g_savedSeq = j.seq; g_lastSaveMs = msNow(); }
    return ok;
}

[[noreturn]] void saverThread() {
    for (;;) {
        if (g_saving) { writeSnapshot(g_job); g_saving = false; }
        else sched::nap(20);
    }
}

bool saveInBackground() {
    if (!g_saverUp && !g_saverFailed) {
        int id = sched::create(saverThread, 32 * 1024);
        if (id < 0) g_saverFailed = true;
        else { sched::setName(id, "Снимок на диск"); sched::setAnyCpu(id); g_saverUp = true; }
    }
    SaveJob j;
    if (!buildSnapshot(j)) return false;
    if (g_saverFailed) return writeSnapshot(j);
    g_job = j;
    g_saving = true;
    return true;
}
}

bool saveToDisk() {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    // Выключение и явное сохранение ждут диск: после них данные обязаны быть там.
    while (g_saving) sched::nap(5);
    SaveJob j;
    return buildSnapshot(j) && writeSnapshot(j);
}

bool loadFromDisk() {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!blk::present() || !g_mounted) { klog::f("снимок: диска нет\n"); return false; }
    Hdr a = readHdr(0), b = readHdr(1);
    klog::f("снимок: раздел с %llu, %llu секторов, слот под снимок %llu секторов\n",
            g_baseLba, g_partSectors, slotSectors());
    klog::f("снимок: слот 0 %s, поколение %llu, %llu байт; слот 1 %s, поколение %llu, %llu байт\n",
            a.ok ? "годен" : "пуст", a.gen, a.len, b.ok ? "годен" : "пуст", b.gen, b.len);

    int first = (b.ok && (!a.ok || b.gen > a.gen)) ? 1 : 0;
    bool loaded = false;
    for (int k = 0; k < 2 && !loaded; ++k) {
        int s = k == 0 ? first : 1 - first;
        Hdr& h = s == 0 ? a : b;
        if (h.ok) loaded = loadSlot(s, h);
    }
    if (!loaded) loaded = loadLegacy();
    if (!loaded) { klog::f("снимок: ни один слот не прочитался\n"); return false; }
    klog::f("снимок: прочитан слот %d, поколение %llu\n", g_curSlot, g_curGen);
    installSystemFiles();
    g_savedSeq = g_seq;
    return true;
}

bool mounted() { return g_mounted; }

namespace {
// Содержимое /tmp и томов в снимок не входит целиком, как в serDir: флаг стоит только на
// самой папке, а не на файлах внутри. Раньше кэш браузера в /tmp считался в снимок, и
// снимок переставал записываться ("не влезает").
void accDir(Node* dir, Stats& s, bool persistDir = true) {
    for (Node* c = dir->firstChild; c; c = c->nextSibling) {
        u8 l = 0; while (c->name[l]) ++l;
        bool persist = persistDir && !(c->flags & NF_VOLATILE);
        if (c->isDir) {
            s.dirs++;
            if (persist) s.persistBytes += 2u + l + 15u;
            accDir(c, s, persist);
        } else {
            s.files++;
            s.bytes += c->size;
            if (persist) s.persistBytes += 2u + l + 15u + 4u + c->size;
        }
    }
    s.persistBytes += 1;
}
}

namespace {
void statsLocked(Stats* out) {
    out->files = 0; out->dirs = 0; out->bytes = 0; out->persistBytes = 0;
    out->partBytes = g_mounted ? g_partSectors * 512 : 0;
    out->persistCap = g_mounted ? (slotSectors() - 1) * 512 : 0;
    if (g_root) accDir(g_root, *out);
}
}  // namespace

void stats(Stats* out) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (out) statsLocked(out);
}

bool tryStats(Stats* out) {
    MutexTry fsLock_(treeLock());
    if (!fsLock_.ok || !out) return false;
    statsLocked(out);
    return true;
}

u64 subtreeBytes(Node* n) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!n) return 0;
    if (!n->isDir) return sizeOf(n);
    if (n->ext) list(n);
    u64 t = 0;
    for (Node* c = n->firstChild; c; c = c->nextSibling) t += subtreeBytes(c);
    return t;
}

bool mount(u64 firstLba, u64 lastLba) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (lastLba < firstLba) return false;
    g_baseLba = firstLba;
    g_partSectors = (lastLba - firstLba) + 1;
    g_mounted = true;
    return loadFromDisk();
}

bool format(u64 firstLba, u64 lastLba) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (lastLba < firstLba) return false;
    g_baseLba = firstLba;
    g_partSectors = (lastLba - firstLba) + 1;
    g_mounted = true;
    g_curSlot = 1; g_curGen = 0;
    return saveToDisk();
}

bool sync() { flushWrites(); return g_mounted ? saveToDisk() : false; }

bool unsaved() { return g_mounted && g_seq != g_savedSeq; }
u64 lastSaveMs() { return g_lastSaveMs; }
bool lastSaveOk() { return g_lastSaveOk; }

bool autosave(u64 now, u64 quietMs) {
    // Зовётся из цикла интерфейса: занят замок (программа пишет на флешку) - сохраним в
    // следующий раз, а не стоим. На настоящей флешке это были секунды без кадров.
    MutexTry fsLock_(treeLock());
    if (!fsLock_.ok) return false;
    if (!unsaved()) return false;
    if (now - g_lastChangeMs < quietMs) return false;

    if (!g_lastSaveOk && now - g_lastSaveMs < 30000) return false;
    if (g_saving) return false;
    bool ok = saveInBackground();
    if (!ok) g_lastSaveMs = now;
    return ok;
}

void init() {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    g_root = newNode("", true, nullptr);
    installSystemFiles();
}

namespace {
Node* dirAt(const char* path, u16 mode, u8 flags = 0) {
    Node* d = lookup(path, nullptr);
    if (d) { d->flags |= flags; return d->isDir ? d : nullptr; }
    d = mkdirs(path);
    if (d) { d->mode = mode; d->flags |= flags; }
    return d;
}

void fileAt(Node* dir, const char* name, const char* text, bool always = false, u16 mode = 0644) {
    if (!dir) return;
    Node* f = find(dir, name);
    if (f && !always) return;
    u64 n = strlen(text);
    if (f && f->data && f->size == n && !memcmp(f->data, text, n)) return;
    if (!f) { f = createFile(dir, name); if (f) f->mode = mode; }
    if (f) write(f, text, strlen(text), false);
}

void ensureLayout() {
    static const struct { const char* p; u16 mode; } D[] = {
        { "/bin", 0755 }, { "/boot", 0755 }, { "/etc", 0755 }, { "/home", 0755 }, { "/media", 0755 },
        { "/mnt", 0755 }, { "/opt", 0755 }, { "/root", 0700 }, { "/srv", 0755 },
        { "/usr", 0755 }, { "/usr/bin", 0755 }, { "/usr/lib", 0755 }, { "/usr/local/bin", 0755 },
        { "/usr/share/doc/yvakos/examples", 0755 }, { "/usr/share/backgrounds", 0755 },
        { "/usr/share/pixmaps/faces", 0755 }, { "/usr/share/sounds/yvak", 0755 }, { "/usr/share/yvakos/pictures", 0755 },
        { "/var/log", 0755 }, { "/var/cache", 0755 }, { "/var/lib", 0755 }, { "/var/tmp", 01777 },
    };
    for (auto& d : D) dirAt(d.p, d.mode);
    dirAt("/tmp", 01777, NF_VOLATILE);
    dirAt("/run", 0755, NF_VOLATILE);
    dirAt("/proc", 0555, NF_VOLATILE | NF_VIRTUAL);
    dirAt("/dev", 0755, NF_VOLATILE | NF_VIRTUAL);
    Node* hid = dirAt("/etc/.ы", 0755);
    if (hid) hid->flags |= NF_HIDDEN;

    Node* etc = find(g_root, "etc");
    fileAt(etc, "version", "ЫвакОС " YVAK_VERSION "\nЫвак Inc.\n", true);
    fileAt(etc, "os-release",
        "NAME=\"YvakOS\"\n"
        "PRETTY_NAME=\"ЫвакОС " YVAK_VERSION "\"\n"
        "ID=yvakos\n"
        "VERSION=\"" YVAK_VERSION " (" YVAK_CODENAME ")\"\n"
        "VERSION_ID=\"" YVAK_VERSION "\"\n"
        "VERSION_CODENAME=sreda\n", true);
    fileAt(etc, "hostname", "yvakos\n");
    fileAt(etc, "hosts", "127.0.0.1\tlocalhost\n127.0.1.1\tyvakos\n::1\tlocalhost\n");
    fileAt(etc, "issue", "ЫвакОС " YVAK_VERSION " \\n \\l\n\n");
    fileAt(etc, "motd", "Добро пожаловать в ЫвакОС. Список команд: help\n");
    fileAt(etc, "shells", "/bin/ysh\n");
    fileAt(etc, "group",
        "root:x:0:\n"
        "sudo:x:27:\n"
        "audio:x:29:\n"
        "video:x:44:\n"
        "users:x:100:\n");
    fileAt(etc, "fstab",
        "# <устройство>  <точка>  <тип>  <параметры>\n"
        "LABEL=YVAK      /        yvakfs defaults  0 1\n"
        "proc            /proc    proc   defaults  0 0\n"
        "devtmpfs        /dev     devtmpfs defaults 0 0\n"
        "tmpfs           /tmp     tmpfs  defaults  0 0\n");
}
}

namespace {
void mergeInto(Node* src, Node* dst) {
    for (Node* c = src->firstChild; c;) {
        Node* nx = c->nextSibling;
        if (!(c->flags & NF_VOLATILE)) {
            Node* ex = find(dst, c->name);
            if (ex && ex->isDir && c->isDir) mergeInto(c, ex);
            else {
                if (ex) { char nm[NAME_MAX + 1]; uniqueName(dst, c->name, nullptr, nm, sizeof(nm)); rename(c, nm); }
                move(c, dst);
            }
        }
        c = nx;
    }
    if (!src->firstChild) remove(src);
}

Node* subdir(Node* d, const char* name) {
    Node* n = find(d, name);
    if (!n) n = mkdir(d, name);
    return n && n->isDir ? n : nullptr;
}
}

bool sameBytes(Node* a, Node* b) {
    if (!a || !b || a->isDir || b->isDir) return false;
    if (!load(a) || !load(b) || !a->data || !b->data) return false;
    if (a->size != b->size) return false;
    for (u64 i = 0; i < a->size; ++i) if (a->data[i] != b->data[i]) return false;
    return true;
}

void migrateLegacy(Node* home) {
    MutexGuard fsLock_(treeLock());   // ФС общая: рабочий стол, Python, программы Linux
    if (!home || !home->isDir) return;
    int was = g_creator; g_creator = home->uid;
    static const char* const DOCS[] = { "readme.txt", "GUIDE.txt", "docs-yvakcc.txt" };
    static const char* const EX[] = { "hello.ys", "graphics.ys", "structs.ys", "animate.ys", "ask.ys", "files.ys",
                                      "snake.ys", "catch.ys", "hello.c", "calc.c" };
    for (const char* d : DOCS) if (Node* f = find(g_root, d)) if (!f->isDir) remove(f);
    Node* ex = find(home, "Примеры");
    bool fresh = !ex;
    if (!ex) ex = mkdir(home, "Примеры");
    if (ex) {
        for (const char* e : EX) {
            Node* f = find(g_root, e);
            if (!f || f->isDir) continue;
            if (find(ex, e)) remove(f); else move(f, ex);
        }
        Node* sys = lookup("/usr/share/doc/yvakos/examples", nullptr);
        if (sys) for (Node* c = sys->firstChild; c; c = c->nextSibling) if (!find(ex, c->name)) copy(c, ex);
        (void)fresh;
    }
    // Готовые приложения на JavaScript едут в ~/Приложения, чтобы попасть в Пуск.
    if (Node* sysApps = lookup("/usr/share/yvakos/apps", nullptr)) {
        Node* mine = find(home, "Приложения");
        if (!mine) mine = mkdir(home, "Приложения");
        if (mine) for (Node* c = sysApps->firstChild; c; c = c->nextSibling) {
            Node* old = find(mine, c->name);
            // Обновляем только когда сменился app.ini: правки в main.js остаются.
            if (old && sameBytes(find(old, "app.ini"), find(c, "app.ini"))) continue;
            if (old) remove(old);
            copy(c, mine);
        }
    }
    struct { const char* from; const char* to; } M[] = {
        { "Картинки", "Картинки" }, { "Обои", "Картинки/Обои" }, { "Звуки", "Музыка/Звуки" },
    };
    for (auto& m : M) {
        Node* src = find(g_root, m.from);
        if (!src || !src->isDir) continue;
        Node* dst = home;
        char part[64]; int k = 0;
        for (const char* p = m.to;; ++p) {
            if (*p == '/' || !*p) { part[k] = 0; k = 0; dst = dst ? subdir(dst, part) : nullptr; if (!*p) break; }
            else if (k < 63) part[k++] = *p;
        }
        if (dst) mergeInto(src, dst);
    }
    if (Node* t = find(g_root, "~")) if (t->isDir) mergeInto(t, home);
    if (Node* av = find(g_root, "Аватары")) if (av->isDir) {
        g_creator = UID_ROOT;
        if (Node* faces = mkdirs("/usr/share/pixmaps/faces")) mergeInto(av, faces);
    }
    g_creator = was;
}

void installSystemFiles() {
    ensureLayout();
    Node* doc = lookup("/usr/share/doc/yvakos", nullptr);
    Node* ex = doc ? find(doc, "examples") : nullptr;
    if (!doc || !ex) return;
    if (!find(doc, "README")) {
    Node* readme = createFile(doc, "README");
    const char* r =
        "ЫвакОС\n"
        "Файлы хранятся на разделе YVAK флешки (сохранение: save).\n"
        "Команды: help, ls, cd, cat, mkdir, touch, write, rm, echo.\n"
        "Язык YScript: check/build/run <file.ys>. Пример: run ~/Примеры/hello.ys\n"
        "Язык ЫвакCC (подмножество Си): открой .c-файл в ЫвакIDE (иде <file.c>).\n"
        "Справочник: less /usr/share/doc/yvakos/GUIDE.txt и docs-yvakcc.txt рядом\n";
    write(readme, r, strlen(r), false);
    }

    if (!find(ex, "hello.ys")) {
    Node* demo = createFile(ex, "hello.ys");
    const char* d =
        "# First program in YScript (run:  run ~/Примеры/hello.ys)\n"
        "\n"
        "def factorial(n):\n"
        "    if n <= 1:\n"
        "        return 1\n"
        "    return n * factorial(n - 1)\n"
        "\n"
        "print(\"Hello from YScript!\")\n"
        "\n"
        "# a loop\n"
        "i = 0\n"
        "while i < 5:\n"
        "    print(\"tick\", i)\n"
        "    i = i + 1\n"
        "\n"
        "# a list and a for-loop\n"
        "nums = [10, 20, 30]\n"
        "total = 0\n"
        "for x in nums:\n"
        "    total = total + x\n"
        "print(\"sum =\", total)\n"
        "\n"
        "print(\"5! =\", factorial(5))\n"
        "print(\"pi ~\", 3.14)\n"
        "print(\"bitwise:\", 0xF0 | 0x0F)\n";
    write(demo, d, strlen(d), false);
    }

    if (!find(ex, "graphics.ys")) {
    Node* gfx = createFile(ex, "graphics.ys");
    const char* g =
        "# Graphics demo (run:  run ~/Примеры/graphics.ys)\n"
        "window(\"YScript Graphics\", 400, 300)\n"
        "gfx_clear(0x101828)\n"
        "\n"
        "# a row of rectangles\n"
        "x = 20\n"
        "while x < 380:\n"
        "    gfx_rect(x, 40, 30, 30, rgb(x % 255, 120, 200))\n"
        "    x = x + 40\n"
        "\n"
        "gfx_line(20, 100, 380, 260, 0xFFCC00)\n"
        "gfx_text(20, 130, \"Hello from YScript graphics!\", 0xFFFFFF)\n"
        "\n"
        "# memory (pointers): store and read back a value\n"
        "p = alloc(16)\n"
        "poke32(p, 12345)\n"
        "gfx_text(20, 160, \"peek32 = \" + peek32(p), 0x9FE0A0)\n"
        "free(p)\n"
        "\n"
        "gfx_flush()\n"
        "print(\"drew a window; click its taskbar button to view\")\n";
    write(gfx, g, strlen(g), false);
    }

    if (!find(ex, "structs.ys")) {
    Node* st = createFile(ex, "structs.ys");
    const char* s =
        "# Structs demo\n"
        "struct Point:\n"
        "    x\n"
        "    y\n"
        "\n"
        "struct Rect:\n"
        "    pos\n"
        "    w\n"
        "    h\n"
        "\n"
        "def area(r):\n"
        "    return r.w * r.h\n"
        "\n"
        "p = Point(10, 20)\n"
        "print(\"point:\", p, \"x=\", p.x)\n"
        "p.x = 99\n"
        "print(\"after p.x = 99:\", p.x)\n"
        "\n"
        "r = Rect(Point(0, 0), 40, 5)\n"
        "print(\"rect:\", r)\n"
        "print(\"area:\", area(r))\n"
        "print(\"nested field r.pos.x =\", r.pos.x)\n";
    write(st, s, strlen(s), false);
    }

    if (!find(ex, "animate.ys")) {
    Node* an = createFile(ex, "animate.ys");
    const char* a =
        "# Animation demo - press Esc to stop (run:  run ~/Примеры/animate.ys)\n"
        "window(\"Bouncing box\", 400, 300)\n"
        "x = 0\n"
        "dx = 4\n"
        "while True:\n"
        "    gfx_clear(0x101828)\n"
        "    gfx_rect(x, 130, 40, 40, rgb(80, 200, 160))\n"
        "    gfx_text(10, 10, \"press Esc to stop\", 0x88AACC)\n"
        "    gfx_flush()\n"
        "    x = x + dx\n"
        "    if x > 360:\n"
        "        dx = -4\n"
        "    if x < 0:\n"
        "        dx = 4\n"
        "    sleep(16)\n";
    write(an, a, strlen(a), false);
    }

    if (!find(ex, "ask.ys")) {
    Node* ak = createFile(ex, "ask.ys");
    const char* a =
        "# Interactive input demo (run from terminal:  run ~/Примеры/ask.ys)\n"
        "name = input(\"What is your name? \")\n"
        "print(\"Hello,\", name)\n"
        "print(\"Your name has\", len(name), \"characters.\")\n";
    write(ak, a, strlen(a), false);
    }

    if (!find(ex, "files.ys")) {
    Node* fl = createFile(ex, "files.ys");
    const char* fdemo =
        "# File I/O demo\n"
        "write_file(\"/tmp/note.txt\", \"saved by YScript\\n\")\n"
        "text = read_file(\"/tmp/note.txt\")\n"
        "print(\"file says:\", text)\n"
        "print(\"uptime seconds:\", uptime())\n";
    write(fl, fdemo, strlen(fdemo), false);
    }

    if (!find(ex, "snake.ys")) {
    Node* sn = createFile(ex, "snake.ys");
    const char* s =
        "# Snake game - WASD or arrows, eat yellow food, avoid walls and yourself.\n"
        "# Run:  run ~/Примеры/snake.ys   (Esc to quit)\n"
        "window(\"Snake\", 400, 300)\n"
        "W = 20\n"
        "H = 15\n"
        "C = 20\n"
        "sx = [5]\n"
        "sy = [7]\n"
        "dx = 1\n"
        "dy = 0\n"
        "fx = 12\n"
        "fy = 7\n"
        "score = 0\n"
        "seed = ticks() + 7\n"
        "alive = True\n"
        "while alive:\n"
        "    ev = poll_event()\n"
        "    while ev != None:\n"
        "        k = ev[1]\n"
        "        if (k == 119 or k == 57346) and dy == 0:\n"
        "            dx = 0\n"
        "            dy = -1\n"
        "        if (k == 115 or k == 57347) and dy == 0:\n"
        "            dx = 0\n"
        "            dy = 1\n"
        "        if (k == 97 or k == 57344) and dx == 0:\n"
        "            dx = -1\n"
        "            dy = 0\n"
        "        if (k == 100 or k == 57345) and dx == 0:\n"
        "            dx = 1\n"
        "            dy = 0\n"
        "        ev = poll_event()\n"
        "    nx = sx[0] + dx\n"
        "    ny = sy[0] + dy\n"
        "    if nx < 0 or nx >= W or ny < 0 or ny >= H:\n"
        "        alive = False\n"
        "    n = len(sx)\n"
        "    i = 0\n"
        "    while i < n:\n"
        "        if sx[i] == nx and sy[i] == ny:\n"
        "            alive = False\n"
        "        i = i + 1\n"
        "    if alive:\n"
        "        grew = nx == fx and ny == fy\n"
        "        if grew:\n"
        "            append(sx, sx[n-1])\n"
        "            append(sy, sy[n-1])\n"
        "            n = n + 1\n"
        "        i = n - 1\n"
        "        while i > 0:\n"
        "            sx[i] = sx[i-1]\n"
        "            sy[i] = sy[i-1]\n"
        "            i = i - 1\n"
        "        sx[0] = nx\n"
        "        sy[0] = ny\n"
        "        if grew:\n"
        "            score = score + 1\n"
        "            seed = seed * 1103515245 + 12345\n"
        "            fx = abs(seed) % W\n"
        "            seed = seed * 1103515245 + 12345\n"
        "            fy = abs(seed) % H\n"
        "        gfx_clear(0x101828)\n"
        "        gfx_rect(fx*C, fy*C, C-2, C-2, 0xF0C000)\n"
        "        i = 0\n"
        "        while i < n:\n"
        "            col = 0x40D080\n"
        "            if i == 0:\n"
        "                col = 0x90FFC0\n"
        "            gfx_rect(sx[i]*C, sy[i]*C, C-2, C-2, col)\n"
        "            i = i + 1\n"
        "        gfx_text(6, 6, \"score \" + score, 0xFFFFFF)\n"
        "        gfx_flush()\n"
        "        sleep(120)\n"
        "gfx_clear(0x201014)\n"
        "gfx_text(150, 130, \"GAME OVER\", 0xFF6060)\n"
        "gfx_text(150, 155, \"score \" + score, 0xFFFFFF)\n"
        "gfx_flush()\n";
    write(sn, s, strlen(s), false);
    }

    if (!find(ex, "catch.ys")) {
    Node* ct = createFile(ex, "catch.ys");
    const char* s =
        "# Catch game - A/D or arrows move the basket, catch yellow items.\n"
        "# Run:  run ~/Примеры/catch.ys   (Esc to quit)\n"
        "window(\"Catch\", 400, 300)\n"
        "px = 170\n"
        "score = 0\n"
        "lives = 3\n"
        "ix = 100\n"
        "iy = 0\n"
        "seed = ticks() + 3\n"
        "while lives > 0:\n"
        "    ev = poll_event()\n"
        "    while ev != None:\n"
        "        k = ev[1]\n"
        "        if k == 97 or k == 57344:\n"
        "            px = px - 26\n"
        "        if k == 100 or k == 57345:\n"
        "            px = px + 26\n"
        "        ev = poll_event()\n"
        "    if px < 0:\n"
        "        px = 0\n"
        "    if px > 340:\n"
        "        px = 340\n"
        "    iy = iy + 9\n"
        "    if iy > 262:\n"
        "        if ix + 16 > px and ix < px + 60:\n"
        "            score = score + 1\n"
        "        else:\n"
        "            lives = lives - 1\n"
        "        iy = 0\n"
        "        seed = seed * 1103515245 + 12345\n"
        "        ix = abs(seed) % 372\n"
        "    gfx_clear(0x101828)\n"
        "    gfx_rect(ix, iy, 16, 16, 0xF0C000)\n"
        "    gfx_rect(px, 274, 60, 12, 0x60A0F0)\n"
        "    gfx_text(6, 6, \"score \" + score + \"   lives \" + lives, 0xFFFFFF)\n"
        "    gfx_flush()\n"
        "    sleep(33)\n"
        "gfx_clear(0x201014)\n"
        "gfx_text(120, 130, \"GAME OVER  score \" + score, 0xFF8080)\n"
        "gfx_flush()\n";
    write(ct, s, strlen(s), false);
    }

    if (!find(ex, "hello.c")) {
    Node* hc = createFile(ex, "hello.c");
    const char* hcSrc =
        "// First program in ЫвакCC (open in ЫвакIDE, toggle language to Си, press Запустить)\n"
        "func main() {\n"
        "    clear(0x14171C);\n"
        "    rect(20, 20, 600, 360, 0x1F2530);\n"
        "    text(40, 40, \"Hello from YvakCC!\", 0xFFD35C);\n"
        "    text(40, 70, \"A tiny C-subset compiler that runs inside the kernel.\", 0xC8D0DC);\n"
        "\n"
        "    int i = 0;\n"
        "    while (i < 5) {\n"
        "        int x = 40 + i * 100;\n"
        "        int h = 20 + i * 30;\n"
        "        rect(x, 300 - h, 60, h, 0x4FA0E0);\n"
        "        i = i + 1;\n"
        "    }\n"
        "\n"
        "    flush();\n"
        "    int j = 0;\n"
        "    while (j < 400) {\n"
        "        wait();\n"
        "        j = j + 1;\n"
        "    }\n"
        "    exit();\n"
        "}\n";
    write(hc, hcSrc, strlen(hcSrc), false);
    }

    if (!find(ex, "calc.c")) {
    Node* clc = createFile(ex, "calc.c");
    const char* ccSrc =
        "// Functions and recursion in YvakCC (open in ЫвакIDE, toggle language to Си)\n"
        "func factorial(int n) {\n"
        "    if (n <= 1) {\n"
        "        return 1;\n"
        "    }\n"
        "    int prev = factorial(n - 1);\n"
        "    return n * prev;\n"
        "}\n"
        "\n"
        "func barColor(int i) {\n"
        "    if (i % 2 == 0) {\n"
        "        return 0x4FA0E0;\n"
        "    }\n"
        "    return 0xE0A04F;\n"
        "}\n"
        "\n"
        "func main() {\n"
        "    clear(0x14171C);\n"
        "    text(20, 20, \"Factorials 1..6, computed recursively\", 0xFFD35C);\n"
        "\n"
        "    int maxW = 560;\n"
        "    int i = 1;\n"
        "    while (i <= 6) {\n"
        "        int f = factorial(i);\n"
        "        int w = f;\n"
        "        if (w > maxW) {\n"
        "            w = maxW;\n"
        "        }\n"
        "        int y = 40 + i * 30;\n"
        "        rect(20, y, w, 20, barColor(i));\n"
        "        i = i + 1;\n"
        "    }\n"
        "\n"
        "    flush();\n"
        "    int j = 0;\n"
        "    while (j < 400) {\n"
        "        wait();\n"
        "        j = j + 1;\n"
        "    }\n"
        "    exit();\n"
        "}\n";
    write(clc, ccSrc, strlen(ccSrc), false);
    }

    if (!find(doc, "GUIDE.txt")) {
    Node* man = createFile(doc, "GUIDE.txt");
    const char* m =
        "==============================================\n"
        "  YScript - language guide for YvakOS\n"
        "==============================================\n"
        "\n"
        "YScript is a small Python-like language. Source files use the .ys\n"
        "extension and compile to bytecode run by the built-in VM.\n"
        "Numbers: exact 64-bit ints, plus fixed-point floats (16.16).\n"
        "\n"
        "-- Running (from the terminal) --\n"
        "  check <file.ys>   check syntax only\n"
        "  build <file.ys>   compile to bytecode (report size)\n"
        "  run   <file.ys>   run the program\n"
        "  ide  [file.ys]    open the editor (YvakIDE)\n"
        "Top-level code runs directly (no main() required).\n"
        "\n"
        "-- Syntax basics --\n"
        "Indentation defines blocks (use Tab). '#' starts a comment.\n"
        "  x = 5                 # variable\n"
        "  name = \"world\"\n"
        "  print(\"hello\", name)  # -> hello world\n"
        "\n"
        "-- Structs --\n"
        "  struct Point:\n"
        "      x\n"
        "      y\n"
        "  p = Point(10, 20)\n"
        "  print(p.x, p.y); p.x = 99\n"
        "  # fields can hold any value, incl. other structs (see ~/Примеры/structs.ys)\n"
        "\n"
        "-- Control flow --\n"
        "  if x > 0:\n"
        "      print(\"positive\")\n"
        "  elif x == 0:\n"
        "      print(\"zero\")\n"
        "  else:\n"
        "      print(\"negative\")\n"
        "\n"
        "  i = 0\n"
        "  while i < 5:\n"
        "      print(i)\n"
        "      i = i + 1\n"
        "      if i == 3:\n"
        "          break        # also: continue\n"
        "\n"
        "  for x in range(1, 5):\n"
        "      print(x)\n"
        "\n"
        "-- Functions --\n"
        "  def add(a, b):\n"
        "      return a + b\n"
        "  print(add(2, 3))\n"
        "Functions may call themselves (recursion).\n"
        "\n"
        "-- Lists --\n"
        "  xs = [10, 20, 30]\n"
        "  print(xs[0], len(xs))\n"
        "  append(xs, 40)\n"
        "  xs[1] = 99\n"
        "  for v in xs:\n"
        "      print(v)\n"
        "\n"
        "-- Operators --\n"
        "  + - * / %          arithmetic ( / is integer when both are ints )\n"
        "  == != < > <= >=    comparison\n"
        "  and or not         logic\n"
        "  & | ^ ~ << >>      bitwise (integers)\n"
        "  0xFF               hex integer literals\n"
        "\n"
        "-- Built-in functions --\n"
        "  print, len, str, int, float, bool, abs\n"
        "  range(n) / range(a,b) / range(a,b,step)\n"
        "  append(list, x), chr(n), ord(s), hex(n), rgb(r,g,b)\n"
        "  input(\"prompt \")  reads a line from the terminal\n"
        "\n"
        "-- System library --\n"
        "Memory (pointers):\n"
        "  p = alloc(64); poke32(p, 123); print(peek32(p)); free(p)\n"
        "  also peek8/16, poke8/16\n"
        "Files:\n"
        "  write_file(path, text); text = read_file(path)\n"
        "  h = open(path, \"r\"|\"w\"|\"a\"); read(h); write(h, s); close(h)\n"
        "Time:\n"
        "  ticks(), uptime(), sleep(ms)\n"
        "Graphics window:\n"
        "  window(title, w, h)\n"
        "  gfx_clear(color), gfx_rect(x,y,w,h,color), gfx_pixel(x,y,color)\n"
        "  gfx_line(x0,y0,x1,y1,color), gfx_text(x,y,str,color), gfx_flush()\n"
        "  colors are 0xRRGGBB or rgb(r,g,b)\n"
        "Interactive (programs run live now, UI stays responsive):\n"
        "  sleep(ms)                # animate without freezing the desktop\n"
        "  name = input(\"prompt \")  # read a line from the terminal\n"
        "  ev = poll_event()        # None, or [type, a, b]; type 1=key (a=char)\n"
        "  press Esc to stop a running program\n"
        "  demos:  run ~/Примеры/animate.ys   run ~/Примеры/ask.ys\n"
        "Raw:\n"
        "  syscall(n, a, b, c, d)   # 1=ticks 2=uptime 3=sleep 4=alloc 5=free\n"
        "See demos:  run ~/Примеры/graphics.ys   run ~/Примеры/files.ys\n"
        "\n"
        "==============================================\n"
        "  YvakCC - a C-subset compiler for YvakOS\n"
        "==============================================\n"
        "\n"
        "YvakCC compiles a small subset of C straight to real x86-64 machine\n"
        "code (no bytecode, no VM) and runs it as a ring-3 program, same as\n"
        "any host-built app. Source files use the .c extension.\n"
        "\n"
        "-- Using it --\n"
        "Open a .c file from Files, or run: ide <file.c>\n"
        "Then in YvakIDE use the menu item \"Language: YScript/C\" to switch\n"
        "the editor to C before pressing Check / Run (the editor remembers\n"
        "your last choice, so switch once per session).\n"
        "There is no check/build/run <file.c> shell command yet - use the IDE.\n"
        "\n"
        "-- Syntax --\n"
        "  func name(int a, int b) { ... }   up to 4 params, all type int\n"
        "  int x = expr;                     locals must be initialized\n"
        "  x = expr;  if (c) {..} else {..}  while (c) {..}  return expr;\n"
        "  + - * / %   == != < > <= >=   && ||   !   unary -\n"
        "  decimal and 0x hex integer literals; // line comments\n"
        "A program is one or more func declarations, and must define main().\n"
        "Functions may call each other in any order, including recursion.\n"
        "There are no globals, no structs, no pointers, and string values\n"
        "can only be literal arguments to print()/text() - no string variables.\n"
        "\n"
        "-- Built-in calls (syscall intrinsics) --\n"
        "  exit()  print(\"s\")  getpid()  wait()\n"
        "  clear(color)  rect(x,y,w,h,color)  pixel(x,y,color)\n"
        "  text(x,y,\"s\",color)  flush()\n"
        "  colors are 0xRRGGBB; window canvas is 640x400\n"
        "\n"
        "See demos:  ~/Примеры/hello.c (graphics)   ~/Примеры/calc.c (functions + recursion)\n"
        "Full reference: less /usr/share/doc/yvakos/docs-yvakcc.txt\n"
        "\n"
        "-- Coming next (later phases) --\n"
        "  Window events + threads + interactive input; structs and\n"
        "  pointers types; building runnable apps (icon in Start menu).\n"
        "\n"
        "Happy hacking!\n";
    write(man, m, strlen(m), false);
    }

    if (!find(doc, "docs-yvakcc.txt")) {
    Node* ccdoc = createFile(doc, "docs-yvakcc.txt");
    const char* cd =
        "==============================================\n"
        "  YvakCC - a C-subset compiler for YvakOS\n"
        "==============================================\n"
        "\n"
        "YvakCC (lang/cc.cpp) is a single-pass compiler that turns a small\n"
        "subset of C into real x86-64 machine code - not bytecode, not a VM.\n"
        "It runs inside the kernel itself (no host toolchain involved) and\n"
        "the output is a flat position-independent binary compatible with\n"
        "process::launch(), the same entry point used by apps built on the\n"
        "host and shipped with the OS. Source files use the .c extension.\n"
        "\n"
        "This is v0.1: a small, deliberately restricted language. It is\n"
        "meant to be grown in stages (see the plan in kernel/src/lang/cc.hpp).\n"
        "\n"
        "-- Using it --\n"
        "  1. Open Files and double-click a .c file (routes to YvakIDE), or\n"
        "     run  ide <file.c>  from the terminal.\n"
        "  2. In YvakIDE, use menu \"Language: YScript/C\" (or the button) to\n"
        "     switch the editor to C - it defaults to YScript, and Check/Run\n"
        "     use whichever language is currently selected.\n"
        "  3. Press \"Check\" to compile without launching (syntax + codegen\n"
        "     errors are reported in the console), or \"Run\" to compile and\n"
        "     launch the program as a window (same as any ring-3 app).\n"
        "There is currently no shell check/build/run <file.c> like YScript\n"
        "has for .ys - only the IDE drives YvakCC end to end.\n"
        "\n"
        "-- Program shape --\n"
        "A program is one or more function declarations; nothing may appear\n"
        "outside a function body, and main() (no parameters) is required:\n"
        "\n"
        "  func main() {\n"
        "      print(\"hi\");\n"
        "      exit();\n"
        "  }\n"
        "\n"
        "Functions take 0-4 parameters, always typed 'int', and may call any\n"
        "other function in the file regardless of declaration order,\n"
        "including themselves (recursion works - each call gets its own\n"
        "stack frame):\n"
        "\n"
        "  func factorial(int n) {\n"
        "      if (n <= 1) { return 1; }\n"
        "      return n * factorial(n - 1);\n"
        "  }\n"
        "\n"
        "-- Types and variables --\n"
        "The only type is a 64-bit integer ('int'). There is no float, no\n"
        "char, no string type, no arrays, no structs, no pointers, and no\n"
        "global variables. Locals must be declared with an initializer and\n"
        "are not block-scoped (a variable declared inside an if/while stays\n"
        "visible for the rest of the enclosing function):\n"
        "\n"
        "  int x = 5;        // ok\n"
        "  int y;             // error - v0.1 requires '= value'\n"
        "  x = x + 1;         // assignment to an existing local\n"
        "\n"
        "Up to 16 locals (including parameters) per function, up to 16\n"
        "functions per program, up to 8 arguments per call.\n"
        "\n"
        "-- Statements --\n"
        "  int x = expr;               declare + initialize\n"
        "  x = expr;                   assign\n"
        "  name(args);                 call as a statement\n"
        "  if (expr) { .. } else { .. }   else branch is optional\n"
        "  while (expr) { .. }\n"
        "  return [expr];\n"
        "\n"
        "-- Expressions --\n"
        "  literals: decimal (123) and hex (0xFF); no float literals\n"
        "  unary:    -x   !x\n"
        "  binary:   * / %   + -   < > <= >=   == !=   &&   ||\n"
        "  && and || short-circuit (right side is skipped when possible)\n"
        "  ( expr )  grouping; calls are only valid as primary expressions\n"
        "  no ++ -- += -= etc, no ternary ?:, no comma operator\n"
        "  '/' and '%' are signed integer division/remainder\n"
        "\n"
        "-- Strings --\n"
        "String literals (\"...\") exist ONLY as direct arguments to print()\n"
        "and text() below - there are no string variables, no concatenation,\n"
        "and no way to convert a number to a string. To show a computed\n"
        "value, draw it (e.g. as a bar with rect()) instead of printing it.\n"
        "Escapes: \\n \\t \\\" \\\\ .\n"
        "\n"
        "-- Built-in calls (syscall intrinsics) --\n"
        "These are the only callable names besides functions you define:\n"
        "  exit()                       terminate the program\n"
        "  print(\"text\")                write to the terminal/IDE console\n"
        "  getpid()                     current process id, in the result\n"
        "  wait()                       yield ~one timer tick (10ms)\n"
        "  clear(color)                 fill the program's window\n"
        "  rect(x, y, w, h, color)      filled rectangle\n"
        "  pixel(x, y, color)           single pixel\n"
        "  text(x, y, \"str\", color)     draw text (str MUST be a literal)\n"
        "  flush()                      present the window's canvas\n"
        "Colors are 0xRRGGBB. The program window canvas is 640x400 - draw\n"
        "calls outside that area are simply clipped.\n"
        "A program that opens a window should call flush() after drawing\n"
        "and then wait() in a loop to stay on screen (see ~/Примеры/hello.c) - if it\n"
        "returns from main() right away the window closes immediately.\n"
        "\n"
        "-- What's not there yet --\n"
        "for-loops, break/continue, arrays, structs, pointers, floats,\n"
        "strings as values, globals, block scoping, more than int, a\n"
        "shell-level check/build/run for .c files, and file-extension icons\n"
        "for compiled binaries. Treat it as an early, hand-written backend -\n"
        "useful for small self-contained demos, not as a full C compiler.\n"
        "\n"
        "See demos:  ide ~/Примеры/hello.c   ide ~/Примеры/calc.c\n"
        "YScript reference (the other language on this OS): less /usr/share/doc/yvakos/GUIDE.txt\n"
        "\n"
        "Happy hacking!\n";
    write(ccdoc, cd, strlen(cd), false);
    }
}
}
