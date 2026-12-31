// ЫвакОС - отмена действий с файлами. Порядок шагов и повтор живут в undo_log.hpp, здесь
// переезды по настоящим папкам и список "что откуда попало в Корзину" (~/.ывак/корзина/откуда).
#include "safe.hpp"
#include "fileundo.hpp"
#include "copyjob.hpp"
#include "fileutil.hpp"
#include "undo_log.hpp"
#include "../fs/mount.hpp"
#include "../lib/string.h"
#include "../ui/locale.hpp"

namespace yvak::desk {
namespace {
constexpr int PATH_CAP = 1024;
constexpr u64 SYNC_MAX = 8ull << 20;          // больше между дисками - в фоне, с окошком
constexpr const char* ORIGIN_DIR = "корзина";
constexpr const char* ORIGIN_FILE = "откуда";

UndoLog g_log(allocBytes, freeBytes);
bool g_muted = false;

void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int n = (int)strlen(d); scopy(d + n, s, cap - n); }
bool sameDisk(fs::Node* a, fs::Node* b) { return mount::find(a) == mount::find(b); }

const char* splitLast(char* path) {
    int k = (int)strlen(path) - 1;
    while (k > 0 && path[k] != '/') --k;
    if (path[k] != '/') return nullptr;
    path[k] = 0;
    return path + k + 1;
}

// --- откуда попало в Корзину: строки "имя в Корзине<TAB>прежний путь" ---

bool plain(const char* s) { for (; *s; ++s) if (*s == '\t' || *s == '\n') return false; return true; }

// Прежний путь для имени; заодно собирает список без него и без того, чего в Корзине уже нет.
bool originTake(const char* name, char* out, int cap, bool rewrite, const char* addName, const char* addPath) {
    fs::Node* dir = appDataDir(ORIGIN_DIR);
    fs::Node* f = fs::find(dir, ORIGIN_FILE);
    int len = 0;
    char* b = f ? readAll(f, &len) : nullptr;
    u64 room = (u64)len + (addName ? strlen(addName) + strlen(addPath) + 2 : 0) + 1;
    char* w = rewrite ? (char*)allocBytes(room) : nullptr;
    u64 k = 0;
    bool found = false;
    for (int i = 0; b && i < len;) {
        int e = i, tab = -1;
        while (e < len && b[e] != '\n') { if (b[e] == '\t' && tab < 0) tab = e; ++e; }
        if (tab > i) {
            b[tab] = 0;
            char end = e < len ? b[e] : 0;
            if (e < len) b[e] = 0;
            bool mine = !strcmp(b + i, name);
            if (mine && e < len) { scopy(out, b + tab + 1, cap); found = true; }
            if (w && !mine && fs::find(trashDir(), b + i)) {
                u64 l = strlen(b + i);
                memcpy(w + k, b + i, l); k += l; w[k++] = '\t';
                l = strlen(b + tab + 1);
                memcpy(w + k, b + tab + 1, l); k += l; w[k++] = '\n';
            }
            if (e < len) b[e] = end;
        }
        i = e + 1;
    }
    if (w && addName) {
        u64 l = strlen(addName);
        memcpy(w + k, addName, l); k += l; w[k++] = '\t';
        l = strlen(addPath);
        memcpy(w + k, addPath, l); k += l; w[k++] = '\n';
    }
    if (w) { writeAll(dir, ORIGIN_FILE, w, (int)k); freeBytes(w); }
    if (b) freeBytes(b);
    return found;
}
void originAdd(const char* name, const char* path) {
    char was[PATH_CAP];
    if (plain(name) && plain(path)) originTake(name, was, sizeof(was), true, name, path);
}
bool originOf(const char* name, char* out, int cap) { return originTake(name, out, cap, false, nullptr, nullptr); }
void originForget(const char* name) { char was[PATH_CAP]; originTake(name, was, sizeof(was), true, nullptr, nullptr); }

// Освободить имя name в папке dir для узла, который сейчас зовётся иначе: ищу такое
// промежуточное, чтобы оно было свободно и там, где узел лежит, и там, куда едет.
bool tempName(fs::Node* n, fs::Node* dir, char* out, int cap) {
    for (int i = 1; i < 100; ++i) {
        char num[8] = { '.', '~', (char)('0' + i / 10), (char)('0' + i % 10), 0 };
        scopy(out, "перенос", cap);
        scat(out, num, cap);
        if (!fs::find(n->parent, out) && !fs::find(dir, out)) return true;
    }
    return false;
}

// --- чем двигает журнал ---

bool logMove(const char* from, const char* to) {
    char path[PATH_CAP];
    scopy(path, to, sizeof(path));
    const char* name = splitLast(path);
    fs::Node* n = fs::lookup(from, nullptr);
    fs::Node* dir = name ? fs::lookup(path[0] ? path : "/", nullptr) : nullptr;
    if (!n || !dir || !dir->isDir || fs::find(dir, name)) return false;
    fs::Node* t = trashDir();
    bool out = t && n->parent == t, in = t && dir == t;
    char was[256];
    scopy(was, n->name, sizeof(was));
    if (!sameDisk(n, dir) && (n->isDir ? fs::subtreeBytes(n) : fs::sizeOf(n)) >= SYNC_MAX) {
        if (strcmp(n->name, name)) return false;
        transfer(nullptr, n, dir, true);          // доедет само, окошко хода покажет
        return true;
    }
    if (!relocate(n, dir, name)) return false;
    if (out) originForget(was);
    if (in) originAdd(name, from);
    return true;
}
bool logTrash(const char* path, char* out, int cap) {
    fs::Node* n = fs::lookup(path, nullptr);
    fs::Node* t = trashDir();
    // На чужом диске Корзины нет, а стирать копию насовсем по Ctrl+Z нельзя.
    if (!n || !t || !sameDisk(n, t) || !moveToTrash(n)) return false;
    fs::pathOf(n, out, cap);
    return true;
}
constexpr UndoLog::Files FILES = { logMove, logTrash };

void report(const UndoLog::Result& r, const char* head) {
    if (!r.what) return;
    if (!r.failed) { notifyQuiet(head, r.what, "undo-2"); return; }
    notify(r.done ? "Вернулось не всё" : "Не получилось вернуть",
           "Часть файлов с тех пор удалили, переименовали или их место уже занято.", "undo-2", N_WARN);
}
}

UndoGroup::UndoGroup(const char* what) { if (!g_muted) g_log.begin(what); }
UndoGroup::~UndoGroup() { if (!g_muted) g_log.end(); }

bool trashOrigin(const char* nameInTrash, char* out, int cap) { return originOf(nameInTrash, out, cap); }
bool undoMuted() { return g_muted; }
void undoMoved(const char* what, const char* from, fs::Node* now) {
    if (g_muted || !now) return;
    char to[PATH_CAP];
    fs::pathOf(now, to, sizeof(to));
    if (strcmp(from, to)) g_log.add(what, from, to);
}
void undoCreated(const char* what, fs::Node* made) { undoMoved(what, "", made); }

const char* undoFilesName() { return g_log.undoName(); }
const char* redoFilesName() { return g_log.redoName(); }
void undoFilesReset() { g_log.reset(); }
void undoFiles() {
    g_muted = true;
    UndoLog::Result r = g_log.undo(FILES);
    g_muted = false;
    report(r, "Отменено");
}
void redoFiles() {
    g_muted = true;
    UndoLog::Result r = g_log.redo(FILES);
    g_muted = false;
    report(r, "Повторено");
}

bool relocate(fs::Node* n, fs::Node* dir, const char* name) {
    if (!n || !n->parent || !dir || !fs::validName(name)) return false;
    if (n->parent == dir) return fs::rename(n, name);
    if (fs::find(dir, name)) return false;
    if (!strcmp(n->name, name)) return fs::move(n, dir);
    // Переезд и новое имя - два шага, и промежуточное имя не должно ни с кем столкнуться.
    fs::Node* old = n->parent;
    char was[256], tmp[64];
    scopy(was, n->name, sizeof(was));
    if (!tempName(n, dir, tmp, sizeof(tmp)) || !fs::rename(n, tmp)) return false;
    if (!sameDisk(n, dir)) {
        // Между дисками узел создаётся заново, дальше ищу его по имени.
        if (!fs::move(n, dir)) { fs::rename(n, was); return false; }
        return fs::rename(fs::find(dir, tmp), name);
    }
    if (!fs::move(n, dir)) { fs::rename(n, was); return false; }
    if (fs::rename(n, name)) return true;
    fs::move(n, old);
    fs::rename(n, was);
    return false;
}

// Из сейфа в Корзину дороги нет: там файл лёг бы на диск открытым.
bool trashReaches(fs::Node* n) { fs::Node* t = trashDir(); return n && t && safeOf(n) < 0 && sameDisk(n, t); }

bool moveToTrash(fs::Node* n) {
    fs::Node* t = trashDir();
    if (!n || n == fs::root()) return false;
    if (t && fs::isAncestor(n, t)) return false;              // домашняя папка и всё, что её держит
    if (!t || safeOf(n) >= 0 || fs::isAncestor(t, n)) return fs::remove(n);     // уже в Корзине - насовсем
    char from[PATH_CAP], nm[256];
    fs::pathOf(n, from, sizeof(from));
    fs::uniqueName(t, n->name, nullptr, nm, sizeof(nm));
    if (!relocate(n, t, nm)) return false;
    originAdd(nm, from);
    undoMoved("Удаление", from, fs::find(t, nm));
    return true;
}

void trashedNote(const char* text) {
    u32 id = g_log.lastId();
    notifyAction("В корзине", text, "trash-2", N_INFO, "Вернуть", [id]() {
        if (g_log.lastId() == id) undoFiles();
        else notify("Уже не последнее действие", "Файл можно вернуть из Корзины.", "undo-2", N_INFO);
    });
}

fs::Node* restoreTrashed(fs::Node* n) {
    if (!n) return nullptr;
    char from[PATH_CAP], back[PATH_CAP], was[256];
    fs::pathOf(n, from, sizeof(from));
    scopy(was, n->name, sizeof(was));
    fs::Node* dir = nullptr;
    const char* name = was;
    if (originOf(was, back, sizeof(back)) && (name = splitLast(back))) dir = fs::lookup(back[0] ? back : "/", nullptr);
    if (!name) name = was;
    if (!dir || !dir->isDir || !fs::canCreateIn(dir, fs::UID_USER)) dir = homeDir();
    char nm[256];
    fs::uniqueName(dir, name, nullptr, nm, sizeof(nm));
    if (!relocate(n, dir, nm)) return nullptr;
    originForget(was);
    fs::Node* now = fs::find(dir, nm);
    undoMoved("Восстановление", from, now);
    return now;
}
}
