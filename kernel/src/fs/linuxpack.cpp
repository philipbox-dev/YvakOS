// ЫвакОС - подключение слоя Linux и программ к нему.
#include "linuxpack.hpp"
#include "mount.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"

namespace yvak::linuxpack {
const char* const ROOT_FILE = "/home/linux/root.ylx";
const char* const APPS_DIR = "/home/linux/apps";

namespace {
using fs::Node;
constexpr int ID_CAP = 24;
constexpr const char* EXT = ".ylx";

struct Layer { char id[ID_CAP]; Node* root; };
Layer g_layer[MAX_LAYERS];
Node* g_root = nullptr;
bool g_builtIn = false, g_done = false;
Mutex g_lock;

Node* linuxDir() {
    MutexGuard g(fs::treeLock());
    Node* top = fs::find(fs::root(), "linux");
    if (!top) top = fs::attachNode(fs::root(), "linux", true);
    if (top) top->flags |= fs::NF_VOLATILE;
    return top;
}

Node* appsDir() {
    MutexGuard g(fs::treeLock());
    Node* top = linuxDir();
    Node* a = top ? fs::find(top, "apps") : nullptr;
    if (top && !a) a = fs::attachNode(top, "apps", true);
    if (a) a->flags |= fs::NF_VOLATILE;
    return a;
}

int slotOf(const char* id) {
    for (int i = 0; i < MAX_LAYERS; ++i) if (g_layer[i].root && !strcmp(g_layer[i].id, id)) return i;
    return -1;
}

bool mountRootLocked() {
    if (g_root) return true;
    // Поставленный человеком корень новее того, что пришёл с системой.
    vol::Volume* v = mount::openPack(true, "linux/root.ylx");
    g_builtIn = !v;
    if (!v) v = mount::openPack(false, "linux/root.ylx");
    if (!v) return false;
    g_root = mount::attachVolume(linuxDir(), "debian", v);
    if (!g_root) { delete v; return false; }
    klog::f("слой Linux: подключён, %s\n", g_builtIn ? "с раздела EFI" : "с раздела данных");
    return true;
}

bool mountLayerLocked(const char* id) {
    if (slotOf(id) >= 0) return true;
    int free = -1;
    for (int i = 0; i < MAX_LAYERS && free < 0; ++i) if (!g_layer[i].root) free = i;
    if (free < 0 || strlen(id) >= (u64)ID_CAP) return false;
    char path[64] = "linux/apps/";
    int l = (int)strlen(path), n = (int)strlen(id);
    memcpy(path + l, id, (u64)n);
    memcpy(path + l + n, EXT, strlen(EXT) + 1);
    vol::Volume* v = mount::openPack(true, path);
    if (!v) return false;
    Node* top = mount::attachVolume(appsDir(), id, v);
    if (!top) { delete v; return false; }
    memcpy(g_layer[free].id, id, (u64)n + 1);
    g_layer[free].root = top;
    return true;
}

void mountInstalledLocked() {
    char ids[MAX_LAYERS][ID_CAP];
    int n = 0;
    {
        MutexGuard g(fs::treeLock());
        Node* d = fs::lookup(APPS_DIR, nullptr);
        if (!d || !d->isDir) return;
        fs::list(d);
        for (Node* c = d->firstChild; c && n < MAX_LAYERS; c = c->nextSibling) {
            int l = (int)strlen(c->name) - (int)strlen(EXT);
            if (c->isDir || l < 1 || l >= ID_CAP || strcmp(c->name + l, EXT)) continue;
            memcpy(ids[n], c->name, (u64)l);
            ids[n++][l] = 0;
        }
    }
    for (int i = 0; i < n; ++i)
        if (!mountLayerLocked(ids[i])) klog::f("слой Linux: программа %s не подключилась\n", ids[i]);
}
}

bool mountAll() {
    MutexGuard g(g_lock);
    if (g_done) return g_root != nullptr;
    g_done = true;
    if (!mountRootLocked()) return false;
    mountInstalledLocked();
    return true;
}

bool mountRoot() {
    MutexGuard g(g_lock);
    g_done = true;
    if (!mountRootLocked()) return false;
    mountInstalledLocked();
    return true;
}

bool mountLayer(const char* id) { MutexGuard g(g_lock); return mountLayerLocked(id); }

void unmountRoot() {
    MutexGuard g(g_lock);
    mount::detachVolume(g_root);
    g_root = nullptr;
}

void unmountLayer(const char* id) {
    MutexGuard g(g_lock);
    int i = slotOf(id);
    if (i < 0) return;
    Node* n = g_layer[i].root;
    g_layer[i].root = nullptr;
    g_layer[i].id[0] = 0;
    mount::detachVolume(n);
}

bool rootMounted() { return g_root != nullptr; }
bool rootBuiltIn() { return g_root && g_builtIn; }
Node* layerRoot(int i) { return i >= 0 && i < MAX_LAYERS ? g_layer[i].root : nullptr; }
const char* layerId(int i) { return layerRoot(i) ? g_layer[i].id : ""; }

u32 layerMask(const char* path) {
    constexpr const char* TOP = "/linux/apps";
    int l = (int)strlen(TOP);
    if (strncmp(path, TOP, (u64)l)) return 0;
    u32 all = 0;
    for (int i = 0; i < MAX_LAYERS; ++i) {
        if (!g_layer[i].root) continue;
        if (!path[l]) all |= 1u << i;
        else if (!strcmp(path + l + 1, g_layer[i].id)) return 1u << i;
    }
    return all;
}
}
