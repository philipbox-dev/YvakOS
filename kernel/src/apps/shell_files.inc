// ЫвакОС - ls, cp, mv, rm, rmdir, mkdir, touch: ключи и поведение как в coreutils.
// Права проверяются по каждому имени отдельно (denyPath, denyChange).

bool denyChange(const char* a, const char* who);

// ---- ls ----

struct LsOpts { bool all, lng, human, byTime, bySize, back, one, rec, self; };

struct NodeList {
    fs::Node** v = nullptr; int n = 0, cap = 0;
    ~NodeList() { if (v) heap::kfree(v); }
    bool add(fs::Node* x) {
        if (n == cap) {
            int c = cap ? cap * 2 : 64; fs::Node** p = static_cast<fs::Node**>(heap::kmalloc(sizeof(fs::Node*) * (u64)c));
            if (!p) return false;
            if (n) memcpy(p, v, sizeof(fs::Node*) * (u64)n);
            if (v) heap::kfree(v);
            v = p; cap = c;
        }
        v[n++] = x;
        return true;
    }
    template <typename F> void sort(F&& less) {
        int gap = 1; while (gap < n / 3) gap = gap * 3 + 1;
        for (; gap; gap /= 3) for (int i = gap; i < n; ++i) { fs::Node* t = v[i]; int j = i; for (; j >= gap && less(t, v[j - gap]); j -= gap) v[j] = v[j - gap]; v[j] = t; }
    }
};

u64 lsBytes(fs::Node* c) { return c->isDir ? (u64)4096 : fs::sizeOf(c); }
u64 lsLinks(fs::Node* c) { if (!c->isDir) return 1; u64 k = 2; for (fs::Node* x = c->firstChild; x; x = x->nextSibling) if (x->isDir) ++k; return k; }

// names - как назвать каждый (для файлов, указанных прямо в команде) или nullptr.
void lsLong(const NodeList& l, const char* const* names, const LsOpts& o, bool total) {
    int wl = 1, wu = 1, wg = 1, ws = 1; u64 blocks = 0; char sz[24], num[24];
    auto sizeText = [&](fs::Node* c) { if (o.human) humanStr(lsBytes(c), sz); else sf(sz, sizeof(sz), "%lu", lsBytes(c)); };
    for (int i = 0; i < l.n; ++i) {
        fs::Node* c = l.v[i]; sizeText(c); sf(num, sizeof(num), "%lu", lsLinks(c));
        int d = colsOf(num); if (d > wl) wl = d;
        d = colsOf(ownerName(c->uid)); if (d > wu) wu = d;
        d = colsOf(ownerName(c->gid)); if (d > wg) wg = d;
        d = colsOf(sz); if (d > ws) ws = d;
        blocks += (lsBytes(c) + 1023) / 1024;
    }
    if (total) pf("итого %lu\n", blocks);
    int year = rtc::local().year;
    static const char* const MON[] = { "янв", "фев", "мар", "апр", "мая", "июн", "июл", "авг", "сен", "окт", "ноя", "дек" };
    for (int i = 0; i < l.n; ++i) {
        fs::Node* c = l.v[i]; char m[11]; fs::modeString(c, m); sizeText(c);
        prc(term::C_DIM, m); pf(" %*lu ", wl, lsLinks(c));
        prPadc(0, ownerName(c->uid), wu + 1); prPadc(0, ownerName(c->gid), wg + 1);
        for (int k = colsOf(sz); k < ws; ++k) pr(" ");
        pr(sz);
        rtc::DateTime t = rtc::localFromEpoch(c->mtime);
        pf(" %s %2d ", MON[(t.month + 11) % 12], t.day);
        if (t.year == year) pf("%02d:%02d ", t.hour, t.minute); else pf(" %d ", t.year);
        prc(nameColor(c), names ? names[i] : c->name); pr("\n");
    }
}

void lsShort(const NodeList& l, const char* const* names, const LsOpts& o) {
    auto name = [&](int i) { return names ? names[i] : l.v[i]->name; };
    if (g_out || o.one) { for (int i = 0; i < l.n; ++i) { pr(name(i)); pr("\n"); } return; }
    int w = 0;
    for (int i = 0; i < l.n; ++i) { int c = colsOf(name(i)) + (l.v[i]->isDir ? 1 : 0); if (c > w) w = c; }
    w += 2;
    int cols = term::cols() / w; if (cols < 1) cols = 1;
    for (int i = 0; i < l.n; ++i) {
        prc(nameColor(l.v[i]), name(i)); int used = colsOf(name(i));
        if (l.v[i]->isDir) { prc(nameColor(l.v[i]), "/"); ++used; }
        if ((i + 1) % cols == 0 || i == l.n - 1) pr("\n"); else for (; used < w; ++used) pr(" ");
    }
}

void lsSort(NodeList& l, const LsOpts& o) {
    l.sort([&](fs::Node* a, fs::Node* b) {
        if (o.back) { fs::Node* x = a; a = b; b = x; }
        if (o.byTime && a->mtime != b->mtime) return a->mtime > b->mtime;
        if (o.bySize && fs::sizeOf(a) != fs::sizeOf(b)) return fs::sizeOf(a) > fs::sizeOf(b);
        if (a->isDir != b->isDir) return a->isDir;
        return strcmp(a->name, b->name) < 0;
    });
}

void lsDir(fs::Node* d, const char* shown, const LsOpts& o, bool head, int depth) {
    if (!fs::permits(d, curUid(), fs::M_R)) { fail(2, "невозможно открыть каталог '%s': Отказано в доступе", shown); return; }
    fs::list(d);
    NodeList l;
    for (fs::Node* c = d->firstChild; c; c = c->nextSibling) if (o.all || (c->name[0] != '.' && !(c->flags & fs::NF_HIDDEN))) l.add(c);
    lsSort(l, o);
    if (head) { prc(term::C_INFO, shown); pr(":\n"); }
    if (o.lng) lsLong(l, nullptr, o, true); else if (l.n) lsShort(l, nullptr, o); else if (!g_out && !o.rec) prc(term::C_DIM, "(пусто)\n");
    if (!o.rec || depth > 32) return;
    for (int i = 0; i < l.n && !g_cancel; ++i) {
        if (!l.v[i]->isDir) continue;
        char p[512]; int k = (int)strlen(shown); sf(p, sizeof(p), "%s%s%s", shown, k && shown[k - 1] == '/' ? "" : "/", l.v[i]->name);
        pr("\n"); lsDir(l.v[i], p, o, true, depth + 1);
    }
}

void xLs() {
    LsOpts o{}; Operands ops;
    auto letter = [&](char c) {
        switch (c) { case 'a': case 'A': o.all = true; break; case 'l': case 'n': case 'g': case 'o': o.lng = true; break; case 'h': o.human = true; break; case 't': o.byTime = true; break; case 'S': o.bySize = true; break;
                     case 'r': o.back = true; break; case '1': o.one = true; break; case 'R': o.rec = true; break; case 'd': o.self = true; break; case 'F': case 'p': case 'G': case 'C': break; default: return false; }
        return true;
    };
    if (!getopts("ls", "", nullptr, 0, ops, [&](char c, const char* l, const char* v) {
            if (l) { if (streq(l, "all")) o.all = true; else if (streq(l, "human-readable")) o.human = true; else if (streq(l, "recursive")) o.rec = true; else if (streq(l, "directory")) o.self = true; else if (streq(l, "reverse")) o.back = true; else return !strncmp(l, "color", 5); return true; }
            if (c != '0') return letter(c);
            for (; *v; ++v) if (!letter(*v)) return false;                  // -1R приходит одним куском
            return true; })) { g_status = 2; return; }
    if (!ops.n && !o.self) { lsDir(g_cwd, ".", o, o.rec, 0); return; }
    if (!ops.n) ops.add(".");
    // Сначала файлы одним списком, потом папки по очереди.
    NodeList files, dirs; Operands fileNames, dirNames;
    for (int i = 0; i < ops.n; ++i) {
        fs::Node* f = fs::lookup(ops.v[i], g_cwd);
        if (!f) { fail(2, "невозможно получить доступ к '%s': Нет такого файла или каталога", ops.v[i]); continue; }
        bool dir = f->isDir && !o.self;
        (dir ? dirs : files).add(f); (dir ? dirNames : fileNames).add(ops.v[i]);
    }
    if (files.n) { if (o.lng) lsLong(files, fileNames.v, o, false); else lsShort(files, fileNames.v, o); }
    for (int i = 0; i < dirs.n && !g_cancel; ++i) {
        if (i || files.n) pr("\n");
        lsDir(dirs.v[i], dirNames.v[i], o, dirs.n + files.n > 1 || o.rec, 0);
    }
}

// ---- cp, mv ----

struct CopyOpts { bool rec, noClobber, update, verbose, keepTime; };

const char* baseName(const char* p) { const char* s = p; for (; *p; ++p) if (*p == '/' && p[1] && p[1] != '/') s = p + 1; return s; }

// Временное имя рядом: им занято место, пока новая версия не готова.
void spareName(fs::Node* dir, char* out, int cap) { for (int i = 1; i < 10000; ++i) { sf(out, cap, ".cp-new-%d", i); if (!fs::find(dir, out)) return; } }

// Поставить готовый файл fresh (лежит в той же папке) на место old.
bool putInPlace(fs::Node* fresh, fs::Node* old, const char* name) {
    char aside[64]; spareName(old->parent, aside, sizeof(aside));
    char keep[fs::NAME_MAX + 1]; strcpyN(keep, old->name, sizeof(keep));
    fs::keepVersion(old);
    if (!fs::rename(old, aside)) return false;
    if (!fs::rename(fresh, name)) { fs::rename(old, keep); return false; }
    fs::remove(old);
    return true;
}

bool copyOne(fs::Node* src, const char* from, fs::Node* dir, const char* name, const CopyOpts& o, int depth) {
    if (g_cancel || depth > 64) return false;
    if (!canRead(src, "cp", from)) { g_status = 1; return false; }
    fs::Node* old = fs::find(dir, name);
    if (src->isDir) {
        if (!o.rec) { fail(1, "не указан -r; пропускается каталог '%s'", from); return false; }
        if (fs::isAncestor(src, dir)) { fail(1, "нельзя скопировать каталог '%s' в самого себя", from); return false; }
        if (old && !old->isDir) { fail(1, "нельзя заменить файл '%s' каталогом", name); return false; }
        if (!old && !(old = fs::mkdir(dir, name))) { fail(1, "не создаётся каталог '%s'", name); return false; }
        if (o.verbose) pf("'%s' -> '%s'\n", from, name);
        fs::list(src);
        NodeList l; bool ok = true;
        for (fs::Node* c = src->firstChild; c; c = c->nextSibling) l.add(c);
        for (int i = 0; i < l.n; ++i) { char p[512]; sf(p, sizeof(p), "%s/%s", from, l.v[i]->name); if (!copyOne(l.v[i], p, old, l.v[i]->name, o, depth + 1)) ok = false; }
        return ok;
    }
    if (old == src) { fail(1, "'%s' и '%s' - один и тот же файл", from, name); return false; }
    if (old && old->isDir) { fail(1, "нельзя заменить каталог '%s' файлом", name); return false; }
    if (old && (o.noClobber || (o.update && old->mtime >= src->mtime))) return true;
    if (old && curUid() && !fs::canWrite(old, curUid())) { fail(1, "%s: Отказано в доступе", name); return false; }
    char spare[64]; if (old) spareName(dir, spare, sizeof(spare));
    // Виртуальные файлы (/proc) размера не знают: их копия - то, что они сейчас говорят.
    fs::Node* made;
    if (src->flags & fs::NF_VIRTUAL) { FileText t; made = t.load(src) ? fs::createFile(dir, old ? spare : name) : nullptr; if (made && !fs::write(made, t.d ? t.d : "", t.n, false)) { fs::remove(made); made = nullptr; } }
    else made = fs::copy(src, dir, old ? spare : name);
    if (!made) { fail(1, "'%s' не скопировался: нет места или диск только для чтения", from); return false; }
    if (o.keepTime && !(made->flags & fs::NF_EXTERNAL)) made->mtime = src->mtime;
    if (old) {
        u16 mode = old->mode, uid = old->uid, gid = old->gid;      // права остаются от старого файла
        if (!putInPlace(made, old, name)) { fs::remove(made); fail(1, "'%s' не заменился", name); return false; }
        if (!(made->flags & fs::NF_EXTERNAL)) { made->mode = mode; made->uid = uid; made->gid = gid; }
    }
    if (o.verbose) pf("'%s' -> '%s'\n", from, name);
    return true;
}

bool moveOne(fs::Node* src, const char* from, fs::Node* dir, const char* name, const CopyOpts& o) {
    fs::Node* old = fs::find(dir, name);
    if (old == src) { if (src->parent == dir && !streq(src->name, name)) return fs::rename(src, name); fail(1, "'%s' и '%s' - один и тот же файл", from, name); return false; }
    if (src->flags & fs::NF_MOUNT) { fail(1, "'%s' - подключённый диск, его не перенести", from); return false; }
    if (src->isDir && fs::isAncestor(src, dir)) { fail(1, "нельзя перенести '%s' в самого себя", from); return false; }
    if (old && (o.noClobber || (o.update && old->mtime >= src->mtime))) return true;
    if (old && old->isDir != src->isDir) { fail(1, old->isDir ? "нельзя заменить каталог '%s' файлом" : "нельзя заменить файл '%s' каталогом", name); return false; }
    if (old && old->isDir) { fs::list(old); if (old->firstChild) { fail(1, "'%s': Каталог не пуст", name); return false; } }
    if (old && curUid() && !fs::canWrite(old, curUid())) { fail(1, "%s: Отказано в доступе", name); return false; }

    if (fs::isAncestor(src, g_cwd)) g_cwd = src->parent;           // на другом диске узел будет новым
    fs::Node* home = src->parent; char was[fs::NAME_MAX + 1], tmp[64]; strcpyN(was, src->name, sizeof(was));
    // Едет под временным именем: своё в той папке может быть занято другим файлом.
    spareName(dir, tmp, sizeof(tmp));
    if (fs::find(home, tmp)) { for (int i = 1; i < 10000; ++i) { sf(tmp, sizeof(tmp), ".mv-new-%d", i); if (!fs::find(home, tmp) && !fs::find(dir, tmp)) break; } }
    if (home != dir || old) {
        if (!fs::rename(src, tmp)) { fail(1, "'%s' не переносится: диск только для чтения?", from); return false; }
        if (home != dir && !fs::move(src, dir)) { fs::rename(src, was); fail(1, "'%s' не перенёсся: нет места или диск только для чтения", from); return false; }
        src = fs::find(dir, tmp);
        if (!src) { fail(1, "'%s' не перенёсся", from); return false; }
        if (old ? !putInPlace(src, old, name) : !fs::rename(src, name)) {
            if (home == dir || fs::move(src, home)) if (fs::Node* b = fs::find(home, tmp)) fs::rename(b, was);
            fail(1, "'%s': не получилось имя '%s'", from, name); return false;
        }
    } else if (!fs::rename(src, name)) { fail(1, "'%s': такое имя не подходит: '%s'", from, name); return false; }
    if (o.verbose) pf("переименован '%s' -> '%s'\n", from, name);
    return true;
}

void cpmv(bool move) {
    const char* cmd = move ? "mv" : "cp"; CopyOpts o{}; Operands ops; const char* target = nullptr; bool force = false;
    if (!getopts(cmd, "t", nullptr, 0, ops, [&](char c, const char* l, const char* v) {
            if (l) { if (streq(l, "recursive")) o.rec = true; else if (streq(l, "verbose")) o.verbose = true; else if (streq(l, "no-clobber")) o.noClobber = true; else if (streq(l, "update")) o.update = true; else if (streq(l, "force")) force = true; else return false; return true; }
            switch (c) { case 'r': case 'R': if (move) return false; o.rec = true; break; case 'a': if (move) return false; o.rec = o.keepTime = true; break; case 'p': o.keepTime = true; break;
                         case 'n': o.noClobber = true; break; case 'u': o.update = true; break; case 'v': o.verbose = true; break; case 'f': force = true; break; case 't': target = v; break; default: return false; }
            return true; })) { g_status = 1; return; }
    (void)force;
    if (!target && ops.n > 1) target = ops.v[--ops.n];
    if (!target || !ops.n) {
        pr(move ? "mv [-n -u -v] <откуда>... <куда>\n" : "cp [-r -a -n -u -v -p] <откуда>... <куда>\n  -r с папками, -n не заменять, -u только новее, -v показывать, -a всё как было\n");
        g_status = 1; return;
    }
    if (denyPath(target, cmd)) { g_status = 1; return; }
    if (move) for (int i = 0; i < ops.n; ++i) if (fs::resolve(ops.v[i], g_cwd) && denyChange(ops.v[i], cmd)) { g_status = 1; return; }
    fs::Node* dst = fs::resolve(target, g_cwd); bool into = dst && dst->isDir;
    int tl = (int)strlen(target);
    if (!into && (ops.n > 1 || (tl && target[tl - 1] == '/'))) { fail(1, "целевой '%s' не является каталогом", target); return; }
    fs::Node* dir = dst; const char* name = nullptr;
    if (!into) {
        if (!splitPath(target, dir, name) || !dir || !dir->isDir) { fail(1, "нет такой папки: '%s'", target); return; }
        char keep[256]; strcpyN(keep, name, sizeof(keep));
        fs::Node* src = fs::resolve(ops.v[0], g_cwd);
        if (!src) { fail(1, "'%s': Нет такого файла или каталога", ops.v[0]); return; }
        if (move) moveOne(src, ops.v[0], dir, keep, o); else copyOne(src, ops.v[0], dir, keep, o, 0);
        return;
    }
    for (int i = 0; i < ops.n && !g_cancel; ++i) {
        fs::Node* src = fs::resolve(ops.v[i], g_cwd);
        if (!src) { fail(1, "'%s': Нет такого файла или каталога", ops.v[i]); continue; }
        char keep[fs::NAME_MAX + 1]; strcpyN(keep, src->name, sizeof(keep));
        if (move) moveOne(src, ops.v[i], dir, keep, o); else copyOne(src, ops.v[i], dir, keep, o, 0);
    }
}
void xCp() { cpmv(false); }
void xMv() { cpmv(true); }

// ---- rm, rmdir, mkdir, touch ----

void xRm() {
    bool rec = false, force = false, verbose = false, dirs = false; Operands ops;
    if (!getopts("rm", "", nullptr, 0, ops, [&](char c, const char* l, const char*) {
            if (l) { if (streq(l, "recursive")) rec = true; else if (streq(l, "force")) force = true; else if (streq(l, "verbose")) verbose = true; else return false; return true; }
            switch (c) { case 'r': case 'R': rec = true; break; case 'f': force = true; break; case 'v': verbose = true; break; case 'd': dirs = true; break; default: return false; }
            return true; })) { g_status = 1; return; }
    if (!ops.n) { if (!force) { pr("rm [-r] [-f] [-v] <путь>...\n"); g_status = 1; } return; }
    for (int i = 0; i < ops.n && !g_cancel; ++i) {
        fs::Node* f = fs::resolve(ops.v[i], g_cwd); const char* b = baseName(ops.v[i]);
        if (!f) { if (!force) fail(1, "невозможно удалить '%s': Нет такого файла или каталога", ops.v[i]); continue; }
        if (denyChange(ops.v[i], "rm")) { g_status = 1; continue; }
        if (f == fs::root()) { fail(1, "корень удалять нельзя"); continue; }
        if (streq(b, ".") || streq(b, "..") || streq(b, "./") || streq(b, "../")) { fail(1, "'%s' не удаляю: это текущая папка или та, что над ней", ops.v[i]); continue; }
        if (f->flags & fs::NF_MOUNT) { fail(1, "'%s' - подключённый диск, отключите его: umount", ops.v[i]); continue; }
        if (f->isDir) {
            fs::list(f);
            if (!rec && !(dirs && !f->firstChild)) { fail(1, "невозможно удалить '%s': Это каталог (нужен -r)", ops.v[i]); continue; }
        }
        if (fs::isAncestor(f, g_cwd)) g_cwd = f->parent;
        if (!fs::remove(f)) fail(1, "'%s' не удалился: диск только для чтения или файл системный", ops.v[i]);
        else if (verbose) pf("удалён '%s'\n", ops.v[i]);
    }
}

void xRmdir() {
    Operands ops; if (!getopts("rmdir", "", nullptr, 0, ops, [](char, const char*, const char*) { return false; }) || !ops.n) { if (!ops.n) pr("rmdir <папка>...\n"); g_status = 1; return; }
    for (int i = 0; i < ops.n; ++i) {
        fs::Node* f = fs::resolve(ops.v[i], g_cwd);
        if (!f) { fail(1, "'%s': Нет такого файла или каталога", ops.v[i]); continue; }
        if (!f->isDir) { fail(1, "'%s': Это не каталог", ops.v[i]); continue; }
        if (denyChange(ops.v[i], "rmdir")) { g_status = 1; continue; }
        fs::list(f);
        if (f->firstChild) { fail(1, "'%s': Каталог не пуст", ops.v[i]); continue; }
        if (fs::isAncestor(f, g_cwd)) g_cwd = f->parent;
        if (!fs::remove(f)) fail(1, "'%s' не удалился", ops.v[i]);
    }
}

void xMkdir() {
    bool parents = false, verbose = false; Operands ops;
    if (!getopts("mkdir", "m", nullptr, 0, ops, [&](char c, const char* l, const char*) { if (c == 'p' || (l && streq(l, "parents"))) parents = true; else if (c == 'v') verbose = true; else return c == 'm'; return true; })) { g_status = 1; return; }
    if (!ops.n) { pr("mkdir [-p] <папка>...\n"); g_status = 1; return; }
    for (int i = 0; i < ops.n; ++i) {
        char a[256], full[512]; strcpyN(a, ops.v[i], sizeof(a));
        for (int l = (int)strlen(a); l > 1 && a[l - 1] == '/';) a[--l] = 0;       // mkdir папка/
        if (denyPath(a, "mkdir")) { g_status = 1; continue; }
        if (a[0] == '/') strcpyN(full, a, sizeof(full));
        else { char at[256]; fs::pathOf(g_cwd, at, sizeof(at)); int k = (int)strlen(at); sf(full, sizeof(full), "%s%s%s", at, k && at[k - 1] == '/' ? "" : "/", a); }
        fs::Node* have = fs::resolve(full, nullptr);
        if (have) { if (!parents || !have->isDir) fail(1, "невозможно создать каталог '%s': Файл существует", a); continue; }
        fs::Node* parent; const char* name; bool ok;
        if (parents) ok = fs::mkdirs(full);
        else {
            if (!splitPath(full, parent, name)) { fail(1, "невозможно создать каталог '%s': Нет такого файла или каталога", a); continue; }
            ok = fs::mkdir(parent, name) != nullptr;
        }
        if (!ok) fail(1, "каталог '%s' не создался", a); else if (verbose) pf("создан каталог '%s'\n", a);
    }
}

void xTouch() {
    bool noCreate = false; Operands ops;
    if (!getopts("touch", "", nullptr, 0, ops, [&](char c, const char*, const char*) { if (c == 'c') noCreate = true; return c == 'c' || c == 'a' || c == 'm'; })) { g_status = 1; return; }
    if (!ops.n) { pr("touch [-c] <файл>...\n"); g_status = 1; return; }
    for (int i = 0; i < ops.n; ++i) {
        fs::Node* have = fs::resolve(ops.v[i], g_cwd);
        if (!have && noCreate) continue;
        if (denyPath(ops.v[i], "touch")) { g_status = 1; continue; }
        if (have) { fs::touch(have); continue; }
        fs::Node* parent; const char* name;
        if (!splitPath(ops.v[i], parent, name) || !fs::createFile(parent, name)) fail(1, "'%s' не создался: нет такой папки или имя не подходит", ops.v[i]);
    }
}
