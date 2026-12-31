// ЫвакОС - scp (см. ssh_copy.hpp). На диск пишем отложенной записью: стол не ждёт флешку.
#include "ssh_copy.hpp"
#include "../fs/ramfs.hpp"
#include "../fs/writeback.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"

namespace yvak::desk::sshc {
using namespace net::ssh;
namespace {
constexpr int DEPTH = 24;

const char* leafOf(const char* p) { const char* n = p; for (; *p; ++p) if (*p == '/' && p[1] && p[1] != '/') n = p + 1; return *n == '/' ? n + 1 : n; }
bool join(char* out, const char* dir, const char* name) {
    if (strlen(dir) + strlen(name) + 2 > (u64)PATH) return false;
    scopy(out, dir, PATH);
    u64 n = strlen(out);
    if (n && out[n - 1] != '/') scat(out, "/", PATH);
    scat(out, name, PATH);
    return true;
}
// Имя без черты на конце.
void leafName(const char* p, char* out, int cap) {
    scopy(out, leafOf(p), cap);
    for (u64 n = strlen(out); n && out[n - 1] == '/';) out[--n] = 0;
}

struct Copy {
    const Task& t;
    sftp::Remote r;
    Say say;
    void* ctx;
    char* note;
    int cap;
    bool ok = true;

    void bad(const char* path, const char* why) {
        ok = false;
        if (!note[0]) { scopy(note, path, cap); if (path[0]) scat(note, ": ", cap); scat(note, why, cap); }
    }
    void done(const char* name) { say(ctx, t.talk ? "\r  " : "  "); say(ctx, name); say(ctx, t.talk ? "\x1b[K\n" : "\n"); }

    static bool localDir(const char* path) { MutexGuard g(fs::treeLock()); fs::Node* n = fs::resolve(path, nullptr); return n && n->isDir; }

    // ---- на сервер ----
    static i64 readPart(void* c, u64 off, u8* d, u64 n) {
        MutexGuard g(fs::treeLock());
        fs::Node* f = fs::resolve(static_cast<const char*>(c), nullptr);
        return f && !f->isDir ? fs::readAt(f, off, d, n) : -1;
    }
    void upFile(const char* from, const char* to) {
        u64 size;
        {
            MutexGuard g(fs::treeLock());
            fs::Node* f = fs::resolve(from, nullptr);
            if (!f || !fs::permits(f, fs::UID_USER, fs::M_R)) { bad(from, f ? "нет прав" : "нет такого файла"); return; }
            size = fs::sizeOf(f);
        }
        if (r.put(to, size, 0644, readPart, const_cast<char*>(from))) done(leafOf(from)); else bad("", r.error());
    }
    void upDir(const char* from, const char* to, int depth) {
        if (depth > DEPTH) { bad(from, "слишком глубокая папка"); return; }
        if (!r.mkdir(to)) { bad("", r.error()); return; }
        // Имена читаем по одному: пока копируем, дерево может поменяться.
        char* last = static_cast<char*>(memAlloc(PATH * 2 + 300));
        if (!last) { bad(from, "не хватило памяти"); return; }
        char *a = last + 300, *b = a + PATH;
        for (int i = 0; ok; ++i) {
            bool dir = false;
            {
                MutexGuard g(fs::treeLock());
                fs::Node* d = fs::resolve(from, nullptr);
                if (!d || !fs::list(d)) { bad(from, "папка не читается"); break; }
                fs::Node* c = d->firstChild;
                for (int k = 0; c && k < i; ++k) c = c->nextSibling;
                if (!c) break;
                scopy(last, c->name, 300);
                dir = c->isDir;
            }
            if (!join(a, from, last) || !join(b, to, last)) { bad(last, "слишком длинный путь"); break; }
            if (dir) upDir(a, b, depth + 1); else upFile(a, b);
        }
        memFree(last);
    }

    // ---- к себе ----
    static bool writePart(void* c, u64 off, const u8* d, u64 n) {
        MutexGuard g(fs::treeLock());
        fs::Node* f = fs::resolve(static_cast<const char*>(c), nullptr);
        return f && !f->isDir && fs::writeAt(f, off, reinterpret_cast<const char*>(d), n);
    }
    bool create(const char* path) {
        MutexGuard g(fs::treeLock());
        fs::Node* f = fs::resolve(path, nullptr);
        if (f) return !f->isDir && fs::canWrite(f, fs::UID_USER) && fs::resize(f, 0);
        char dir[PATH];
        scopy(dir, path, PATH);
        char* cut = dir;
        for (char* p = dir; *p; ++p) if (*p == '/') cut = p;
        const char* name = path + (cut - dir) + 1;
        *cut = 0;
        fs::Node* d = fs::resolve(dir[0] ? dir : "/", nullptr);
        return fs::canCreateIn(d, fs::UID_USER) && fs::validName(name) && fs::createFile(d, name);
    }
    void downFile(const char* from, const char* to) {
        if (!create(to)) { bad(to, "не создаётся на нашем диске"); return; }
        bool good = r.get(from, writePart, const_cast<char*>(to));
        MutexGuard g(fs::treeLock());
        fs::Node* f = fs::resolve(to, nullptr);
        if (f && good) fs::flushSoon(f);
        if (good) done(leafOf(from)); else { bad("", r.error()); if (f) fs::remove(f); }
    }
    struct Names { Buf b; };
    void downDir(const char* from, const char* to, int depth) {
        if (depth > DEPTH) { bad(from, "слишком глубокая папка"); return; }
        {
            MutexGuard g(fs::treeLock());
            char dir[PATH];
            leafName(to, dir, PATH);
            fs::Node* d = fs::resolve(to, nullptr);
            if (!d) {
                char up[PATH];
                sftp::fullPath(to, "..", up);
                fs::Node* p = fs::resolve(up, nullptr);
                d = fs::canCreateIn(p, fs::UID_USER) && fs::validName(dir) ? fs::mkdir(p, dir) : nullptr;
            }
            if (!d || !d->isDir) { bad(to, "папка не создаётся на нашем диске"); return; }
        }
        Names n;
        if (!r.list(from, [](void* c, const char* name, const sftp::Attr& a) { Buf& b = static_cast<Names*>(c)->b; b.flag(a.dir); b.str(name); return !b.bad; }, &n)) { bad("", r.error()); return; }
        char* a = static_cast<char*>(memAlloc(PATH * 2 + 300));
        if (!a) { bad(from, "не хватило памяти"); return; }
        char *b = a + PATH, *name = b + PATH;
        for (Reader q(n.b.p(), n.b.size()); q.n && ok;) {
            bool dir = q.flag();
            q.str().text(name, 300);
            if (!fs::validName(name)) { bad(name, "такое имя у нас нельзя"); break; }
            if (!join(a, from, name) || !join(b, to, name)) { bad(name, "слишком длинный путь"); break; }
            if (dir) downDir(a, b, depth + 1); else downFile(a, b);
        }
        memFree(a);
    }

    void all() {
        if (!r.hello()) { bad("", r.error()); return; }
        char name[300], to[PATH];
        const char* dst = t.to[0] ? t.to : ".";
        sftp::Attr at;
        bool intoDir = t.up ? r.stat(dst, at, true) && at.dir : localDir(dst);
        if (r.error()[0]) { bad("", r.error()); return; }
        if (t.nfiles > 1 && !intoDir) { bad(dst, "несколько файлов копируют только в папку, а её нет"); return; }
        for (int i = 0; i < t.nfiles && ok; ++i) {
            const char* from = t.files[i];
            leafName(from, name, sizeof(name));
            if (intoDir && !join(to, dst, name)) { bad(from, "слишком длинный путь"); return; }
            if (!intoDir) scopy(to, dst, PATH);
            bool dir = t.up ? localDir(from) : false;
            if (!t.up) { sftp::Attr a; if (!r.stat(from, a)) { bad("", r.error()); return; } dir = a.dir; }
            if (dir && !t.recursive) { bad(from, "это папка, нужен ключ -r"); return; }
            if (t.up) { if (dir) upDir(from, to, 0); else upFile(from, to); }
            else if (dir) downDir(from, to, 0); else downFile(from, to);
        }
    }
};
}

bool copyFiles(const Task& t, sftp::Pipe& p, Say say, void* ctx, char* note, int cap) {
    Copy c{ t, sftp::Remote(p), say, ctx, note, cap };
    c.all();
    return c.ok;
}
}
