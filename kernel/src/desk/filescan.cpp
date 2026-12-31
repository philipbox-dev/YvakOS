// ЫвакОС - обход папки (см. filescan.hpp).
#include "filescan.hpp"
#include "../fs/mount.hpp"
#include "../lib/lock.hpp"
#include "../lib/mutex.hpp"
#include "fileutil.hpp"

namespace yvak::desk {
namespace {
constexpr int PATH_CAP = 1024;
constexpr u32 MAX_NODES = 2000000;
}

i64 readPiece(const char* path, u64 off, void* buf, u64 n) {
    MutexGuard g(fs::treeLock());
    fs::Node* f = fs::lookup(path, nullptr);
    return f && !f->isDir ? fs::readAt(f, off, buf, n) : -1;
}

void FileScan::path(u32 i, char* out, int cap) const {
    u32 chain[128];
    int n = 0;
    for (u32 k = i; k != ROOT && n < 128; k = nodes_[k].parent) chain[n++] = k;
    int o = 0;
    auto put = [&](const char* s) { while (*s && o < cap - 1) out[o++] = *s++; };
    put(name(ROOT));
    while (n--) { if (!o || out[o - 1] != '/') put("/"); put(name(chain[n])); }
    out[o] = 0;
}

bool FileScan::addDir(u32 i, const char* path, bool hidden) {
    MutexGuard g(fs::treeLock());
    fs::Node* d = fs::lookup(path, nullptr);
    if (!d || !d->isDir || !fs::list(d)) return false;
    int disk = mount::find(d);
    fs::Node* home = homeDir();
    u32 first = (u32)nodes_.size(), n = 0;
    for (fs::Node* c = d->firstChild; c; c = c->nextSibling) {
        if (c->flags & (fs::NF_VIRTUAL | fs::NF_GONE)) continue;
        if (!hidden && ((c->flags & fs::NF_HIDDEN) || c->name[0] == '.')) continue;
        // Другой диск внутри этого - отдельный разговор. Дом может лежать на своём разделе.
        if (c->isDir && mount::find(c) != disk && c != home && !fs::isAncestor(c, home)) continue;
        if (nodes_.size() >= MAX_NODES) break;
        ScanNode s = { i, (u32)names_.size(), 0, 0, c->isDir ? 0 : fs::sizeOf(c), c->mtime, c->isDir };
        if (!names_.append(c->name, strlen(c->name) + 1) || !nodes_.push(s)) return false;
        ++n;
    }
    nodes_[i].first = first;
    nodes_[i].count = n;
    return true;
}

bool FileScan::run(const char* root, bool hidden, const volatile bool& stop, ui::Fn<void(u32)> each) {
    ScanNode r = { 0, 0, 0, 0, 0, 0, true };
    if (!names_.append(root, strlen(root) + 1) || !nodes_.push(r)) return false;
    char p[PATH_CAP];
    for (u32 i = 0; i < nodes_.size() && !stop; ++i) {
        if (i) { seen = i; if (each) each(i); }
        if (!nodes_[i].dir) continue;
        path(i, p, sizeof(p));
        addDir(i, p, hidden);
    }
    return !stop;
}

void FileScan::sumUp() {
    for (u32 i = (u32)nodes_.size(); i-- > 1;) nodes_[nodes_[i].parent].size += nodes_[i].size;
}
}
