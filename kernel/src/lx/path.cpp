// ЫвакОС - пути программ Linux: свой корень процесса, рабочая папка, dirfd, символьные
// ссылки. На FAT и exFAT ссылок нет, поэтому храним их как Cygwin: маленький файл,
// который начинается с "!<symlink>", дальше путь цели (у нас UTF-8, без нуля в конце).
#include "internal.hpp"
#include "../fs/linuxpack.hpp"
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

namespace {
constexpr int STACK_CAP = linuxpack::MAX_LAYERS + 1;

// Одно место пути во всех слоях: слои программ, последним общий корень (если место в нём есть).
struct Stack {
    fs::Node* n[STACK_CAP];
    int count = 0;
    fs::Node* main() const { return count ? n[count - 1] : nullptr; }
    void only(fs::Node* x) { n[0] = x; count = x ? 1 : 0; }
};

// Программам Linux не видны чужие дома, резервные копии и папки .ывак и .версии: там ключи, вход в
// Ывакграм, настройки и старое содержимое файлов.
// Браузер разбирает чужие страницы, и взломанный он не должен их прочитать.
bool secretNode(fs::Node* k) {
    fs::Node* home = k->parent;
    if (!k->isDir || !home) return false;
    if (k->uid == fs::UID_NEIGHBOUR || !strcmp(k->name, "ЫвакОС-копии")) return true;
    fs::Node* homes = home->parent;
    return homes && homes->parent == fs::root() && !strcmp(homes->name, "home") && (!strcmp(k->name, ".ывак") || !strcmp(k->name, ".версии"));
}

fs::Node* findAny(fs::Node* d, const char* name);
fs::Node* child(fs::Node* d, const char* name) {
    fs::Node* k = findAny(d, name);
    return k && secretNode(k) ? nullptr : k;
}
fs::Node* findAny(fs::Node* d, const char* name) {
    fs::Node* k = fs::find(d, name);
    if (k) return k;
    fs::list(d);
    return fs::find(d, name);
}

// Шаг вниз. Файл верхнего слоя закрывает всё под собой, папки складываются.
void step(Stack& s, const char* name) {
    Stack r;
    for (int i = 0; i < s.count; ++i) {
        fs::Node* k = s.n[i]->isDir ? child(s.n[i], name) : nullptr;
        if (!k) continue;
        if (!k->isDir) { if (!r.count) r.only(k); else continue; break; }
        r.n[r.count++] = k;
    }
    s = r;
}

void rootStack(Proc* p, Stack& s) {
    for (int i = 0; p->layers && i < linuxpack::MAX_LAYERS; ++i)
        if (p->layers >> i & 1) if (fs::Node* r = linuxpack::layerRoot(i)) s.n[s.count++] = r;
    char our[PATH_CAP * 2];
    ourPath(p, "/", our, sizeof(our));
    if (fs::Node* base = fs::lookup(our, nullptr)) s.n[s.count++] = base;
    else s.count = 0;
}

bool walkLinux(Proc* p, const char* lpath, bool followLast, char* resolved, Stack& out) {
    char path[PATH_CAP];
    if (!joinPath("/", lpath, path, PATH_CAP)) return false;
    for (int hops = 0; hops <= MAX_LINKS; ++hops) {
        // Идём по частям пути; встретили ссылку - подставляем цель и начинаем заново.
        char done[PATH_CAP] = "/";
        int dl = 1;
        const char* s = path + 1;
        Stack cur;
        rootStack(p, cur);
        bool restarted = false;
        while (cur.count && *s) {
            const char* e = s;
            while (*e && *e != '/') ++e;
            int l = (int)(e - s);
            bool last = !*e || !e[1];
            if (!cur.main()->isDir) return false;
            char name[PATH_CAP];
            if (l >= PATH_CAP) return false;
            memcpy(name, s, (u64)l); name[l] = 0;
            if (fs::Node* m = mounted(p, done, dl, name)) cur.only(m);
            else step(cur, name);
            fs::Node* next = cur.main();
            if (!next) return false;
            char target[PATH_CAP];
            if ((!last || followLast) && !next->isDir && linkTarget(next, target, PATH_CAP) >= 0) {
                char joined[PATH_CAP * 2];
                if (!joinPath(done, target, joined, PATH_CAP)) return false;
                int jl = (int)strlen(joined);
                if (*e) scopy(joined + jl, e, (int)sizeof(joined) - jl);
                if (!joinPath("/", joined, path, PATH_CAP)) return false;
                restarted = true;
                break;
            }
            if (dl > 1 && dl < PATH_CAP - 1) done[dl++] = '/';
            for (int i = 0; i < l && dl < PATH_CAP - 1; ++i) done[dl++] = name[i];
            done[dl] = 0;
            s = *e ? e + 1 : e;
        }
        if (restarted) continue;
        if (cur.count && resolved) scopy(resolved, done, PATH_CAP);
        out = cur;
        return cur.count > 0;
    }
    return false;   // ELOOP
}
}

void* lookupLinux(Proc* p, const char* lpath, bool followLast, char* resolved) {
    Stack s;
    return walkLinux(p, lpath, followLast, resolved, s) ? s.main() : nullptr;
}

int mergedDirs(Proc* p, const char* lpath, void** out, int cap) {
    Stack s;
    if (!p->layers || !walkLinux(p, lpath, true, nullptr, s) || s.count > cap) return 0;
    for (int i = 0; i < s.count; ++i) { if (!s.n[i]->isDir) return 0; fs::list(s.n[i]); out[i] = s.n[i]; }
    return s.count;
}

int linuxPathOf(Proc* p, int dirfd, const char* upath, char* out) {
    const char* base = p->cwd;
    if (upath[0] != '/' && dirfd != AT_FDCWD) {
        FdHold fHold(p, dirfd);
        Fd* f = fHold.f;
        if (!f) return -E_BADF;
        if (f->kind != FD_DIR && f->kind != FD_PROCDIR) return -E_NOTDIR;
        base = f->path;
    }
    if (!joinPath(base, upath, out, PATH_CAP)) return -E_RANGE;
    // Свой номер в /proc - то же, что self: дальше его знают только под этим именем.
    if (!strncmp(out, "/proc/", 6)) {
        const char* s = out + 6;
        int pid = 0;
        if (!strncmp(s, "thread-self", 11)) { pid = p->pid; s += 11; }
        else while (*s >= '0' && *s <= '9' && pid < 100000000) pid = pid * 10 + (*s++ - '0');
        if (pid == p->pid && (!*s || *s == '/')) {
            char rest[PATH_CAP];
            scopy(rest, s, PATH_CAP);
            scopy(out, "/proc/self", PATH_CAP);
            scopy(out + 10, rest, PATH_CAP - 10);
        }
    }
    return 0;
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
