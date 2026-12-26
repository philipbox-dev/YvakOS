// ЫвакОС - пакеты на диске. Формат тот же YPAK, что и у tools/mkypak.py, так что
// пакет можно собрать и с компьютера.
#include "fileutil.hpp"
#include "pkg_fs.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
using namespace pkg;
constexpr const char* DIR_APPS = "Приложения";
constexpr const char* DIR_THEMES = "Темы";
constexpr const char* DIR_AUTO = "Автозапуск";
constexpr int MAX_DEPTH = 8;
constexpr u64 HEADER_RESERVE = 1u << 16;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int i = (int)strlen(d); scopy(d + i, s, cap - i); }

const char* dirOf(int type) { return type == T_APP ? DIR_APPS : type == T_THEME ? DIR_THEMES : DIR_AUTO; }
const char* extOf(int type) { return type == T_THEME ? ".ytheme" : ".yapp"; }

// Куда лёг файл пакета. package.ini внутри приложения и есть его app.ini, у темы
// настоящие настройки лежат в theme.ini и описание просто не копируем.
bool targetName(const Package& p, const File& f, char* out, int cap) {
    if (strcmp(f.path, "package.ini")) { scopy(out, f.path, cap); return true; }
    if (p.info.type == T_THEME) return false;
    for (int i = 0; i < p.nfiles; ++i) if (!strcmp(p.files[i].path, "app.ini")) return false;
    scopy(out, "app.ini", cap);
    return true;
}

struct Writer {
    char* buf;
    u64 cap, n;
    void raw(const void* d, u64 len) {
        if (n + len <= cap) memcpy(buf + n, d, len);
        n += len;
    }
    void u16le(u32 v) { u8 b[2] = { (u8)v, (u8)(v >> 8) }; raw(b, 2); }
    void u32le(u32 v) { u8 b[4] = { (u8)v, (u8)(v >> 8), (u8)(v >> 16), (u8)(v >> 24) }; raw(b, 4); }
    void file(const char* path, const char* data, u32 size) {
        u32 l = (u32)strlen(path);
        u16le(l); raw(path, l); u32le(size); raw(data, size);
    }
};

struct Collect {
    // nullptr на первом проходе: считаем размер и количество. Тут обязателен
    // инициализатор: без него указатель брался со стека, и первый проход писал
    // файлы в случайную память. У меня так испортилась таблица шрифта, а потом
    // вылетела паника в memcpy.
    Writer* w = nullptr;
    u32 count = 0;
    u64 bytes = 0;
    bool bad = false;
};

void walk(fs::Node* d, const char* prefix, Collect& c, int depth) {
    if (depth > MAX_DEPTH) { c.bad = true; return; }
    fs::list(d);
    for (fs::Node* n = d->firstChild; n; n = n->nextSibling) {
        char path[PATH_LEN];
        scopy(path, prefix, sizeof(path));
        scat(path, n->name, sizeof(path));
        if (n->isDir) {
            scat(path, "/", sizeof(path));
            walk(n, path, c, depth + 1);
            continue;
        }
        if (!fs::load(n)) { c.bad = true; continue; }
        ++c.count;
        c.bytes += n->size;
        if (c.w) c.w->file(path, n->data ? n->data : "", (u32)n->size);
    }
}

void manifest(char* m, int cap, const char* name, int type, const char* extra) {
    m[0] = 0;
    scat(m, "name=", cap); scat(m, name, cap);
    scat(m, "\nauthor=", cap); scat(m, userName(), cap);
    scat(m, "\nversion=1.0\ntype=", cap); scat(m, typeKey(type), cap);
    scat(m, "\n", cap);
    if (extra) scat(m, extra, cap);
}
}

void pkgTarget(const Info& in, char* out, int cap) {
    fs::pathOf(homeDir(), out, cap);
    scat(out, "/", cap);
    scat(out, dirOf(in.type), cap);
    scat(out, "/", cap);
    scat(out, in.name, cap);
    scat(out, extOf(in.type), cap);
}

bool pkgIsInstalled(const Info& in) {
    char p[256];
    pkgTarget(in, p, sizeof(p));
    return fs::resolve(p, nullptr) != nullptr;
}

bool pkgInstall(const Package& p, char* err, int cap) {
    char root[256];
    pkgTarget(p.info, root, sizeof(root));
    // Сначала проверяю, что есть главный файл: полустановленное приложение хуже
    // отказа.
    bool ok = false;
    const char* need = p.info.type == T_THEME ? "theme.ini" : "main.js";
    for (int i = 0; i < p.nfiles; ++i) if (!strcmp(p.files[i].path, need)) ok = true;
    if (!ok) { scopy(err, p.info.type == T_THEME ? "В теме нет файла theme.ini." : "В пакете нет файла main.js.", cap); return false; }
    if (fs::Node* old = fs::resolve(root, nullptr)) fs::remove(old);
    if (!fs::mkdirs(root)) { scopy(err, "Не создалась папка для пакета.", cap); return false; }
    for (int i = 0; i < p.nfiles; ++i) {
        char rel[PATH_LEN], full[420];
        if (!targetName(p, p.files[i], rel, sizeof(rel))) continue;
        scopy(full, root, sizeof(full));
        scat(full, "/", sizeof(full));
        scat(full, rel, sizeof(full));
        int e = (int)strlen(full);
        while (e > 0 && full[e - 1] != '/') --e;
        char dir[420];
        scopy(dir, full, e);
        fs::mkdirs(dir);
        if (!fs::writePath(full, (const char*)p.data + p.files[i].off, p.files[i].size)) {
            fs::Node* n = fs::resolve(root, nullptr);
            if (n) fs::remove(n);
            scopy(err, "Не хватило места на диске.", cap);
            return false;
        }
    }
    return true;
}

bool pkgBuild(fs::Node* src, char* out, int cap, char* err, int errCap) {
    char name[64];
    scopy(name, src->name, sizeof(name));
    int nl = (int)strlen(name);
    while (nl > 0 && name[nl - 1] != '.') --nl;
    if (nl > 1) name[nl - 1] = 0;
    bool theme = hasExt(src->name, ".ytheme");
    bool script = !src->isDir && !theme;
    int type = theme ? T_THEME : script ? T_SCRIPT : T_APP;

    char man[320], extra[120] = "";
    fs::Node* ini = nullptr;
    if (src->isDir) {
        fs::list(src);
        ini = fs::find(src, "app.ini");
        if (fs::find(src, "package.ini")) type = -1;
    }
    if (ini && fs::load(ini) && ini->data) {
        int k = 0;
        for (u64 i = 0; i + 4 < ini->size && k == 0; ++i) if (!memcmp(ini->data + i, "desk", 4)) k = 1;
        if (k) scopy(extra, "permissions=desk\n", sizeof(extra));
    }
    if (type >= 0) manifest(man, sizeof(man), name, type, extra);

    Collect c;
    u64 extraBytes = type >= 0 ? strlen(man) + 1 : 0;
    if (src->isDir) walk(src, "", c, 0);
    else if (fs::load(src)) { ++c.count; c.bytes = src->size; }
    if (c.bad || !c.count || c.bytes + extraBytes > MAX_SIZE) { scopy(err, "Пакет получается слишком большим или файлы не читаются.", errCap); return false; }
    u64 cap2 = c.bytes + extraBytes + HEADER_RESERVE + (u64)c.count * (PATH_LEN + 6);
    char* buf = (char*)allocBytes(cap2);
    if (!buf) { scopy(err, "Не хватило памяти.", errCap); return false; }
    Writer w{ buf, cap2, 0 };
    w.raw("YPAK", 4);
    w.u32le(c.count + (type >= 0 ? 1 : 0));
    if (type >= 0) w.file("package.ini", man, (u32)strlen(man));
    Collect c2; c2.w = &w;
    if (src->isDir) walk(src, "", c2, 0);
    else w.file(theme ? "theme.ini" : "main.js", src->data ? src->data : "", (u32)src->size);

    fs::Node* parent = src->parent;
    char file[80];
    scopy(file, name, sizeof(file));
    scat(file, ".ypk", sizeof(file));
    bool ok = w.n <= cap2 && writeAll(parent, file, buf, (int)w.n);
    freeBytes(buf);
    if (!ok) { scopy(err, "Не записался файл пакета.", errCap); return false; }
    fs::pathOf(parent, out, cap);
    scat(out, "/", cap);
    scat(out, file, cap);
    return true;
}

int pkgList(PkgInstalled* out, int cap) {
    struct D { const char* dir; int type; };
    const D dirs[] = { { DIR_APPS, T_APP }, { DIR_THEMES, T_THEME }, { DIR_AUTO, T_SCRIPT } };
    int n = 0;
    for (const D& d : dirs) {
        fs::Node* f = fs::find(homeDir(), d.dir);
        if (!f || !f->isDir) continue;
        fs::list(f);
        for (fs::Node* c = f->firstChild; c && n < cap; c = c->nextSibling) {
            PkgInstalled& e = out[n++];
            scopy(e.name, c->name, sizeof(e.name));
            int dot = (int)strlen(e.name);
            while (dot > 0 && e.name[dot - 1] != '.') --dot;
            if (dot > 1) e.name[dot - 1] = 0;
            fs::pathOf(c, e.path, sizeof(e.path));
            e.type = d.type;
        }
    }
    return n;
}

bool pkgRemove(const char* path) {
    fs::Node* n = fs::resolve(path, nullptr);
    return n && fs::remove(n);
}
}
