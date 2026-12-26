// ЫвакОС - пути программ Linux: свой корень процесса, рабочая папка, dirfd, символьные
// ссылки. На FAT и exFAT ссылок нет, поэтому храним их как Cygwin: маленький файл,
// который начинается с "!<symlink>", дальше путь цели (у нас UTF-8, без нуля в конце).
#include "internal.hpp"
#include "path.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/string.h"

namespace yvak::lx {
namespace {
constexpr int MAX_LINKS = 40;
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
}

bool joinPath(const char* base, const char* rel, char* out, int cap) {
    char tmp[PATH_CAP * 2];
    int n = 0;
    auto add = [&](const char* s) { for (; *s && n < (int)sizeof(tmp) - 1; ++s) tmp[n++] = *s; };
    if (rel[0] != '/') { add(base); add("/"); }
    add(rel);
    tmp[n] = 0;
    int o = 0;
    out[o++] = '/';
    for (int i = 0; i < n;) {
        while (i < n && tmp[i] == '/') ++i;
        int s = i;
        while (i < n && tmp[i] != '/') ++i;
        int l = i - s;
        if (!l || (l == 1 && tmp[s] == '.')) continue;
        if (l == 2 && tmp[s] == '.' && tmp[s + 1] == '.') {
            if (o > 1) { --o; while (o > 1 && out[o - 1] != '/') --o; }
            continue;
        }
        if (o > 1) { if (o >= cap - 1) return false; out[o++] = '/'; }
        if (o + l >= cap) return false;
        memcpy(out + o, tmp + s, (u64)l); o += l;
    }
    out[o] = 0;
    return true;
}

void ourPath(Proc* p, const char* lp, char* out, int cap) {
    if (!p->root[0]) { scopy(out, lp, cap); return; }
    scopy(out, p->root, cap);
    int n = (int)strlen(out);
    scopy(out + n, lp[1] ? lp : "", cap - n);
    if (!out[0]) scopy(out, "/", cap);
}

int linkTarget(void* node, char* out, int cap) {
    fs::Node* n = static_cast<fs::Node*>(node);
    if (!n || n->isDir) return -1;
    u64 size = fs::sizeOf(n);
    if (size < LINK_MAGIC_LEN || size >= (u64)LINK_MAGIC_LEN + (u64)cap) return -1;
    char buf[PATH_CAP + 16];
    if (size > sizeof(buf)) return -1;
    if (fs::readAt(n, 0, buf, size) != (i64)size || memcmp(buf, LINK_MAGIC, LINK_MAGIC_LEN)) return -1;
    int l = (int)(size - LINK_MAGIC_LEN);
    memcpy(out, buf + LINK_MAGIC_LEN, (u64)l);
    out[l] = 0;
    return l;
}

namespace {
// Подставленная папка (Proc::mountAt) на месте done + "/" + name.
fs::Node* mounted(Proc* p, const char* done, int dl, const char* name) {
    if (!p->mountAt[0][0]) return nullptr;
    char full[PATH_CAP];
    scopy(full, done, PATH_CAP);
    int n = dl;
    if (n > 1 && n < PATH_CAP - 1) full[n++] = '/';
    scopy(full + n, name, PATH_CAP - n);
    for (int i = 0; i < MAX_MOUNTS; ++i)
        if (p->mountAt[i][0] && !strcmp(p->mountAt[i], full)) return fs::lookup(p->mountTo[i], nullptr);
    return nullptr;
}
}

void* lookupLinux(Proc* p, const char* lpath, bool followLast, char* resolved) {
    char path[PATH_CAP];
    if (!joinPath("/", lpath, path, PATH_CAP)) return nullptr;
    for (int hops = 0; hops <= MAX_LINKS; ++hops) {
        // Идём по частям пути; встретили ссылку - подставляем цель и начинаем заново.
        char done[PATH_CAP] = "/";
        int dl = 1;
        const char* s = path + 1;
        fs::Node* cur = nullptr;
        {
            char our[PATH_CAP * 2];
            ourPath(p, "/", our, sizeof(our));
            cur = fs::lookup(our, nullptr);
        }
        bool restarted = false;
        while (cur && *s) {
            const char* e = s;
            while (*e && *e != '/') ++e;
            int l = (int)(e - s);
            bool last = !*e || !e[1];
            if (!cur->isDir) return nullptr;
            char name[PATH_CAP];
            if (l >= PATH_CAP) return nullptr;
            memcpy(name, s, (u64)l); name[l] = 0;
            fs::Node* next = mounted(p, done, dl, name);
            if (!next) next = fs::find(cur, name);
            if (!next) { fs::list(cur); next = fs::find(cur, name); }
            if (!next) return nullptr;
            char target[PATH_CAP];
            if ((!last || followLast) && !next->isDir && linkTarget(next, target, PATH_CAP) >= 0) {
                char base[PATH_CAP];
                scopy(base, done, PATH_CAP);
                char joined[PATH_CAP * 2];
                if (!joinPath(base, target, joined, PATH_CAP)) return nullptr;
                int jl = (int)strlen(joined);
                if (*e) { scopy(joined + jl, e, (int)sizeof(joined) - jl); }
                if (!joinPath("/", joined, path, PATH_CAP)) return nullptr;
                restarted = true;
                break;
            }
            if (dl > 1 && dl < PATH_CAP - 1) done[dl++] = '/';
            for (int i = 0; i < l && dl < PATH_CAP - 1; ++i) done[dl++] = name[i];
            done[dl] = 0;
            cur = next;
            s = *e ? e + 1 : e;
        }
        if (restarted) continue;
        if (cur && resolved) scopy(resolved, done, PATH_CAP);
        return cur;
    }
    return nullptr;   // ELOOP
}

int linuxPathOf(Proc* p, int dirfd, const char* upath, char* out) {
    const char* base = p->cwd;
    if (upath[0] != '/' && dirfd != AT_FDCWD) {
        FdHold fHold(p, dirfd);
        Fd* f = fHold.f;
        if (!f) return -E_BADF;
        if (f->kind != FD_DIR) return -E_NOTDIR;
        base = f->path;
    }
    return joinPath(base, upath, out, PATH_CAP) ? 0 : -E_RANGE;
}

// Папка-родитель и имя для создания: ссылки в середине пути разворачиваются.
void* parentOf(Proc* p, const char* lp, const char*& name) {
    int cut = 0;
    for (int i = 0; lp[i]; ++i) if (lp[i] == '/') cut = i;
    name = lp + cut + 1;
    char dir[PATH_CAP];
    scopy(dir, lp, cut + 1 > 1 ? cut + 1 : 2);
    fs::Node* d = static_cast<fs::Node*>(lookupLinux(p, dir, true));
    return d && d->isDir ? d : nullptr;
}
}
