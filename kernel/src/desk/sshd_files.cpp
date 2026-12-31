// ЫвакОС - SFTP-сервер: файлы с правами обычного пользователя (см. sshd.hpp).
#include "sshd.hpp"
#include "fileutil.hpp"
#include "../apps/shell.hpp"
#include "../fs/ramfs.hpp"
#include "../fs/writeback.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"

namespace yvak::desk::sshd {
using namespace net::ssh;
using namespace net::ssh::sftp;
namespace {
constexpr int HANDLES = 32;
constexpr u32 EPOCH_2000 = 946684800;
constexpr u16 ME = fs::UID_USER;

// Всё ниже под treeLock.
// Узел по пути, если до него можно дойти: x на каждой папке.
fs::Node* reach(const char* path, Status& s) {
    fs::Node* n = fs::resolve(path, nullptr);
    if (!n) { s = S_NO_FILE; return nullptr; }
    for (fs::Node* p = n->parent; p; p = p->parent) if (!fs::permits(p, ME, fs::M_X)) { s = S_DENIED; return nullptr; }
    s = S_OK;
    return n;
}
fs::Node* parentOf(const char* path, const char*& name, Status& s) {
    char dir[PATH];
    scopy(dir, path, PATH);
    int cut = 0;
    for (int i = 0; dir[i]; ++i) if (dir[i] == '/') cut = i;
    name = path + cut + 1;
    dir[cut] = 0;
    fs::Node* d = reach(cut ? dir : "/", s);
    if (d && (!fs::canCreateIn(d, ME) || !fs::validName(name))) { s = S_DENIED; return nullptr; }
    return d;
}
void fill(fs::Node* n, Attr& a) {
    a.dir = n->isDir;
    a.size = n->isDir ? 0 : fs::sizeOf(n);
    a.mode = n->mode & 0777;
    a.uid = n->uid; a.gid = n->gid;
    a.mtime = n->mtime + EPOCH_2000;
}

struct UserFiles : Files {
    struct Handle { char path[PATH]; bool used, write, append, dir; int next; };
    Handle* h = nullptr;
    char home_[128] = {};

    bool good(int i, bool dir) { return i >= 0 && i < HANDLES && h[i].used && h[i].dir == dir; }
    int take(const char* path, bool dir) {
        for (int i = 0; i < HANDLES; ++i) if (!h[i].used) { h[i] = Handle{}; scopy(h[i].path, path, PATH); h[i].used = true; h[i].dir = dir; return i; }
        return -1;
    }
    const char* home() override { return home_; }

    Status stat(const char* path, Attr& a) override {
        MutexGuard g(fs::treeLock());
        Status s;
        if (fs::Node* n = reach(path, s)) fill(n, a);
        return s;
    }
    Status open(const char* path, u32 f, int& id) override {
        MutexGuard g(fs::treeLock());
        Status s;
        bool write = f & (F_WRITE | F_APPEND);
        fs::Node* n = reach(path, s);
        if (n && n->isDir) return S_FAILURE;
        if (n && (f & F_EXCL) && (f & F_CREATE)) return S_FAILURE;
        if (n && !fs::permits(n, ME, write ? 0 : fs::M_R)) return S_DENIED;
        if (n && write && !fs::canWrite(n, ME)) return S_DENIED;
        if (!n) {
            if (s != S_NO_FILE || !write || !(f & F_CREATE)) return s;
            const char* name;
            fs::Node* d = parentOf(path, name, s);
            if (!d) return s;
            n = fs::createFile(d, name);
            if (!n) return S_FAILURE;
        } else if (write && (f & F_TRUNC) && !fs::resize(n, 0)) return S_FAILURE;
        id = take(path, false);
        if (id < 0) return S_FAILURE;
        h[id].write = write;
        h[id].append = f & F_APPEND;
        return S_OK;
    }
    Status read(int i, u64 off, u8* to, u32 want, u32& got) override {
        if (!good(i, false) || h[i].write) return S_FAILURE;
        MutexGuard g(fs::treeLock());
        Status s;
        fs::Node* n = reach(h[i].path, s);
        if (!n) return s;
        i64 k = fs::readAt(n, off, to, want);
        if (k < 0) return S_FAILURE;
        got = (u32)k;
        return k ? S_OK : S_EOF;
    }
    Status write(int i, u64 off, const u8* d, u32 k) override {
        if (!good(i, false) || !h[i].write) return S_FAILURE;
        MutexGuard g(fs::treeLock());
        Status s;
        fs::Node* n = reach(h[i].path, s);
        if (!n) return s;
        return fs::canWrite(n, ME) && fs::writeAt(n, h[i].append ? fs::sizeOf(n) : off, reinterpret_cast<const char*>(d), k) ? S_OK : S_FAILURE;
    }
    Status close(int i) override {
        if (i < 0 || i >= HANDLES || !h[i].used) return S_FAILURE;
        h[i].used = false;
        if (!h[i].write) return S_OK;
        MutexGuard g(fs::treeLock());
        Status s;
        if (fs::Node* n = reach(h[i].path, s)) fs::flushSoon(n);
        return S_OK;
    }
    Status handleStat(int i, Attr& a) override { return i >= 0 && i < HANDLES && h[i].used ? stat(h[i].path, a) : S_FAILURE; }
    Status openDir(const char* path, int& id) override {
        MutexGuard g(fs::treeLock());
        Status s;
        fs::Node* n = reach(path, s);
        if (!n) return s;
        if (!n->isDir) return S_NO_FILE;
        if (!fs::permits(n, ME, fs::M_R | fs::M_X)) return S_DENIED;
        fs::relist(n);
        if (!fs::list(n)) return S_FAILURE;
        id = take(path, true);
        return id < 0 ? S_FAILURE : S_OK;
    }
    Status next(int i, char* name, int cap, Attr& a) override {
        if (!good(i, true)) return S_FAILURE;
        MutexGuard g(fs::treeLock());
        Status s;
        fs::Node* n = reach(h[i].path, s);
        if (!n) return s;
        int at = h[i].next++;
        if (at < 2) { scopy(name, at ? ".." : ".", cap); fill(at && n->parent ? n->parent : n, a); return S_OK; }
        fs::Node* c = n->firstChild;
        for (int k = 2; c && k < at; ++k) c = c->nextSibling;
        if (!c) return S_EOF;
        scopy(name, c->name, cap);
        fill(c, a);
        return S_OK;
    }
    Status remove(const char* path, bool dir) override {
        MutexGuard g(fs::treeLock());
        Status s;
        fs::Node* n = reach(path, s);
        if (!n) return s;
        if (n->isDir != dir) return S_FAILURE;
        if (!fs::canChange(n, ME)) return S_DENIED;
        if (dir && fs::list(n) && n->firstChild) return S_FAILURE;      // непустую не трогаем
        return fs::remove(n) ? S_OK : S_FAILURE;
    }
    Status mkdir(const char* path) override {
        MutexGuard g(fs::treeLock());
        Status s;
        if (reach(path, s)) return S_FAILURE;
        const char* name;
        fs::Node* d = parentOf(path, name, s);
        return d ? fs::mkdir(d, name) ? S_OK : S_FAILURE : s;
    }
    Status rename(const char* from, const char* to, bool over) override {
        MutexGuard g(fs::treeLock());
        Status s;
        fs::Node* n = reach(from, s);
        if (!n) return s;
        if (!fs::canChange(n, ME)) return S_DENIED;
        const char* name;
        fs::Node* d = parentOf(to, name, s);
        if (!d) return s;
        fs::Node* old = fs::find(d, name);
        if (old == n) return S_OK;
        if (old && (!over || old->isDir || !fs::canChange(old, ME))) return S_FAILURE;
        if (n == d || fs::isAncestor(n, d) || !fs::sameStore(n, d)) return S_FAILURE;
        if (n->parent != d && fs::find(d, n->name) && strcmp(n->name, name)) return S_FAILURE;
        if (old && !fs::remove(old)) return S_FAILURE;
        if (n->parent != d && !fs::move(n, d)) return S_FAILURE;
        return !strcmp(n->name, name) || fs::rename(n, name) ? S_OK : S_FAILURE;
    }
    Status chmod(const char* path, u32 mode) override {
        MutexGuard g(fs::treeLock());
        Status s;
        fs::Node* n = reach(path, s);
        if (!n) return s;
        if (n->uid != ME || (n->flags & fs::NF_VIRTUAL)) return S_DENIED;
        n->mode = (u16)((n->mode & ~0777) | (mode & 0777));
        fs::touch(n);
        return S_OK;
    }
};
}

Files* makeFiles() {
    UserFiles* f = new UserFiles;
    if (!f) return nullptr;
    f->h = static_cast<UserFiles::Handle*>(memAlloc(sizeof(UserFiles::Handle) * HANDLES));
    if (!f->h) { delete f; return nullptr; }
    memset(f->h, 0, sizeof(UserFiles::Handle) * HANDLES);
    scopy(f->home_, shell::userHome(), sizeof(f->home_));
    return f;
}
void freeFiles(Files* x) {
    UserFiles* f = static_cast<UserFiles*>(x);
    if (!f) return;
    for (int i = 0; i < HANDLES; ++i) f->close(i);
    memFree(f->h);
    delete f;
}
}
