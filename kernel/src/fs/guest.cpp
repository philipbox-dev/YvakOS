// ЫвакОС - что из файлов доступно скриптам и приложениям (fs/guest.hpp).
#include "guest.hpp"
#include "ramfs.hpp"
#include "../lib/string.h"

namespace yvak::fs {
namespace {
constexpr int CAP = 512;

bool secretDir(const Node* n) {
    return n->isDir && (n->uid == UID_NEIGHBOUR || !strcmp(n->name, ".ывак") || !strcmp(n->name, ".telegram") || !strcmp(n->name, ".vpn") || !strcmp(n->name, ".версии") || !strcmp(n->name, "ЫвакОС-копии"));
}
bool hasDotDot(const char* p) {
    for (const char* s = p; *s; ++s)
        if ((s == p || s[-1] == '/') && s[0] == '.' && s[1] == '.' && (!s[2] || s[2] == '/')) return true;
    return false;
}
}

bool guestMay(const char* path, bool write, const char* own) {
    if (!path || strlen(path) >= CAP) return false;
    MutexGuard g(treeLock());
    Node* mine = own && *own ? lookup(own, nullptr) : nullptr;
    Node* n = lookup(path, nullptr);
    bool there = n != nullptr;
    if (!there) {
        // Папки по дороге создаёт сама запись, и ".." после них увело бы в другое место.
        if (!write || hasDotDot(path)) return false;
        char up[CAP];
        memcpy(up, path, strlen(path) + 1);
        // Имён, которых ещё нет, узлами не проверить: смотрю их текстом.
        while (!n) {
            int cut = -1;
            for (int i = 0; up[i]; ++i) if (up[i] == '/') cut = i;
            const char* name = up + cut + 1;
            if (!strcmp(name, ".ывак") || !strcmp(name, ".telegram") || !strcmp(name, ".vpn") || !strcmp(name, ".версии") || !strcmp(name, "ЫвакОС-копии")) return own && !strncmp(path, own, strlen(own)) && path[strlen(own)] == '/';
            if (cut < 0) { n = root(); break; }
            up[cut] = 0;
            n = up[0] ? lookup(up, nullptr) : root();
        }
    }
    for (Node* d = n; d; d = d->parent) {
        if (d == mine && d != root()) return true;
        if (secretDir(d)) return !there && own && *own && !hasDotDot(own) && !strncmp(path, own, strlen(own)) && path[strlen(own)] == '/';
        if (d->isDir && d != n && !permits(d, UID_USER, M_X)) return false;
    }
    if (!write) return permits(n, UID_USER, M_R);
    if (there && !n->isDir) return canWrite(n, UID_USER) && !(n->flags & NF_SYSTEM);
    return canCreateIn(n, UID_USER);
}
}
