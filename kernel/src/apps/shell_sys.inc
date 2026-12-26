// ЫвакОС - сведения о системе в виде, привычном по Linux: df, du, free, ps, top, lsblk,
// blkid, mount, umount, uptime, w, vmstat, lscpu, uname, dmidecode, kill, pkill, pgrep.

u64 uptimeSec() { return pit::ticks() / (pit::hz() ? pit::hz() : 1000); }

const char* fsShort(int t) {
    switch (t) {
        case vol::FS_FAT12: case vol::FS_FAT16: case vol::FS_FAT32: return "vfat";
        case vol::FS_EXFAT: return "exfat"; case vol::FS_NTFS: return "ntfs"; case vol::FS_EXT: return "ext4";
        case vol::FS_ISO: return "iso9660"; case vol::FS_BTRFS: return "btrfs"; case vol::FS_XFS: return "xfs";
        case vol::FS_YVAK: return "yvakfs"; default: return "";
    }
}

struct DfRow { char src[48], type[12], at[96]; u64 total, used, avail; };

int dfRows(DfRow* r, int max) {
    int n = 0;
    auto add = [&](const char* src, const char* type, const char* at, u64 total, u64 used, u64 avail) {
        if (n >= max) return;
        DfRow& d = r[n++];
        strcpyN(d.src, src, sizeof(d.src)); strcpyN(d.type, type, sizeof(d.type)); strcpyN(d.at, at, sizeof(d.at));
        d.total = total; d.used = used; d.avail = avail;
    };
    fs::Stats st; fs::stats(&st);
    char dev[24] = "yvakfs", nm[16];
    int sys = blk::systemDev();
    if (sys >= 0 && fs::mounted()) {
        part::Part ps[part::MAX_PARTS]; int np = part::scan(sys, ps, part::MAX_PARTS);
        for (int i = 0; i < np; ++i) if (ps[i].yvak) { procfs::devName(sys, ps[i].index, nm); sf(dev, sizeof(dev), "/dev/%s", nm); }
    }
    u64 cap = st.persistCap ? st.persistCap : meminfo::total();
    u64 used = st.persistCap ? st.persistBytes : st.bytes;
    add(dev, st.persistCap ? "yvakfs" : "tmpfs", "/", cap, used, cap > used ? cap - used : 0);
    if (mount::homeOnDisk()) {
        u64 t = mount::homeTotalBytes(), f = mount::homeFreeBytes();
        add(mount::homeLabel()[0] ? mount::homeLabel() : "YVAKDATA", fsShort(mount::homeFsType()), "/home", t, t - f, f);
    }
    for (int i = 0; i < mount::MAX_MOUNTS; ++i) {
        const mount::Mounted* m = mount::at(i);
        if (!m || !m->used) continue;
        char at[96]; sf(at, sizeof(at), "/media/%s", m->name);
        procfs::devName(m->dev, m->partIndex, nm); sf(dev, sizeof(dev), "/dev/%s", nm);
        u64 t = m->v->totalBytes(), f = m->v->freeBytes();
        add(dev, fsShort(m->v->type), at, t, t > f ? t - f : 0, f);
    }
    return n;
}

void xDf() {
    bool human = false, type = false, si = false, total = false; Operands ops;
    if (!getopts("df", "", nullptr, 0, ops, [&](char c, const char* l, const char*) {
        if (l) { if (streq(l, "total")) { total = true; return true; } return streq(l, "human-readable") ? human = true : false; }
        if (c == 'h') human = true; else if (c == 'H') human = si = true; else if (c == 'T') type = true;
        else if (c != 'k' && c != 'a' && c != 'P') return false;
        return true;
    })) { g_status = 1; return; }
    DfRow* r = static_cast<DfRow*>(heap::kmalloc(sizeof(DfRow) * 24));
    if (!r) { fail(1, "нет памяти"); return; }
    int n = dfRows(r, 23);
    if (ops.n) {
        // df путь: только та строка, где он лежит (самая длинная подходящая точка).
        fs::Node* f = fs::lookup(ops.v[0], g_cwd);
        if (!f) { fail(1, "%s: нет такого пути", ops.v[0]); heap::kfree(r); return; }
        char p[256]; fs::pathOf(f, p, sizeof(p));
        int best = 0, bl = 0;
        for (int i = 1; i < n; ++i) { int l = (int)strlen(r[i].at); if (!strncmp(p, r[i].at, (u64)l) && (!p[l] || p[l] == '/') && l > bl) { best = i; bl = l; } }
        r[0] = r[best]; n = 1;
    }
    if (total) { DfRow t = {}; strcpyN(t.src, "total", 8); strcpyN(t.at, "-", 4); for (int i = 0; i < n; ++i) { t.total += r[i].total; t.used += r[i].used; t.avail += r[i].avail; } r[n++] = t; }
    int w = 15; for (int i = 0; i < n; ++i) if (colsOf(r[i].src) + 1 > w) w = colsOf(r[i].src) + 1;
    pf("%-*s", w, "Filesystem"); if (type) pf("%-9s", "Type");
    if (human) pf("%5s %5s %5s Use%% Mounted on\n", "Size", "Used", "Avail"); else pf("%11s %11s %11s Use%% Mounted on\n", "1K-blocks", "Used", "Available");
    for (int i = 0; i < n; ++i) {
        const DfRow& d = r[i];
        u64 sum = d.used + d.avail; int pct = sum ? (int)((d.used * 100 + sum - 1) / sum) : 0;
        pf("%-*s", w, d.src); if (type) pf("%-9s", d.type);
        if (human) { char a[16], b[16], c[16]; u64 k = si ? 1000 : 1024; humanStr(d.total, a, k); humanStr(d.used, b, k); humanStr(d.avail, c, k); pf("%5s %5s %5s ", a, b, c); }
        else pf("%11lu %11lu %11lu ", d.total / 1024, d.used / 1024, d.avail / 1024);
        char pc[8]; sf(pc, 8, "%d%%", pct); if (colsOf(pc) < 4) pf("%*s", 4 - colsOf(pc), "");
        prc(pct >= 95 ? term::C_WARN : 0, pc); pf(" %s\n", d.at);
    }
    heap::kfree(r);
}

struct Du { bool human = false, all = false, bytes = false; int depth = 1 << 20; };
void duLine(const Du& o, u64 b, const char* path) {
    char s[24];
    if (o.human) humanStr(b, s); else sf(s, 24, "%lu", o.bytes ? b : (b + 1023) / 1024);
    pf("%s\t%s\n", s, path);
}
u64 duWalk(const Du& o, fs::Node* d, char* path, int len, int depth) {
    if (g_cancel) return 0;
    if (!d->isDir) return fs::sizeOf(d);
    u64 sum = 0;
    if (depth < 64 && fs::permits(d, curUid(), fs::M_R | fs::M_X)) {
        fs::list(d);
        for (fs::Node* c = d->firstChild; c; c = c->nextSibling) {
            if (c->flags & fs::NF_VIRTUAL) continue;
            int l = len; int nl = (int)strlen(c->name);
            if (len + nl + 2 >= 1000) continue;
            if (l && path[l - 1] != '/') path[l++] = '/';
            memcpy(path + l, c->name, (u64)nl + 1);
            u64 b = duWalk(o, c, path, l + nl, depth + 1);
            if (!c->isDir && o.all && depth + 1 <= o.depth) duLine(o, b, path);
            path[len] = 0;
            sum += b;
        }
    }
    if (depth <= o.depth) duLine(o, sum, path);
    return sum;
}
void xDu() {
    Du o; Operands ops; bool total = false; static const char* const LA[] = { "max-depth" };
    if (!getopts("du", "d", LA, 1, ops, [&](char c, const char* l, const char* v) {
        if (l) { if (streq(l, "max-depth")) return parseNum(v, o.depth); return false; }
        switch (c) { case 'h': o.human = true; return true; case 's': o.depth = 0; return true; case 'a': o.all = true; return true;
                     case 'b': o.bytes = true; return true; case 'c': total = true; return true; case 'k': case 'x': return true;
                     case 'd': return parseNum(v, o.depth); }
        return false;
    })) { g_status = 1; return; }
    if (!ops.n) ops.add(".");
    char* path = static_cast<char*>(heap::kmalloc(1024));
    if (!path) return;
    u64 sum = 0;
    for (int i = 0; i < ops.n; ++i) {
        fs::Node* f = fs::lookup(ops.v[i], g_cwd);
        if (!f) { fail(1, "%s: нет такого пути", ops.v[i]); continue; }
        strcpyN(path, ops.v[i], 1000);
        u64 b = duWalk(o, f, path, (int)strlen(path), 0);
        if (!f->isDir) duLine(o, b, path);
        sum += b;
    }
    if (total) duLine(o, sum, "total");
    heap::kfree(path);
}

void xFree() {
    int unit = 1; bool human = false, sum = false;
    for (int i = 1; i < g_argc; ++i) for (const char* p = g_argv[i]; *p; ++p)
        switch (*p) { case '-': break; case 'h': human = true; break; case 'm': unit = 1024; break; case 'g': unit = 1024 * 1024; break; case 'k': unit = 1; break; case 'b': unit = 0; break; case 't': sum = true; break; default: break; }
    auto cell = [&](u64 b) { char s[24]; if (human) { humanStr(b, s); int k = (int)strlen(s); if (b >= 1024 && k < 22) { s[k] = 'i'; s[k + 1] = 0; } } else sf(s, 24, "%lu", unit ? b / 1024 / (u64)unit : b); pf("%12s", s); };
    pf("%-8s%12s%12s%12s%12s%12s%12s\n", "", "total", "used", "free", "shared", "buff/cache", "available");
    u64 row[6] = { meminfo::total(), meminfo::used(), pmm::freeBytes(), 0, meminfo::cache(), meminfo::available() };
    pf("%-8s", "Mem:"); for (u64 v : row) cell(v); pr("\n");
    pf("%-8s", "Swap:"); for (int i = 0; i < 3; ++i) cell(0); pr("\n");
    if (sum) { pf("%-8s", "Total:"); for (int i = 0; i < 3; ++i) cell(row[i]); pr("\n"); }
}

// Один список на ps, top, pgrep, pkill: потоки ядра, программы кольца 3 и программы Linux.
struct Proc { bool idle; int pid; char kind; int slot; u64 ticks, bytes; bool run; char name[64]; };   // kind: K, U (кольцо 3), L (Linux)

int procList(Proc* out, int max) {
    int n = 0;
    for (int i = 0; i < sched::maxThreads() && n < max; ++i) {
        sched::ThreadInfo ti;
        if (!sched::info(i, &ti) || !ti.used) continue;
        if (ti.name && streq(ti.name, "Linux")) continue;     // исполнители программ Linux, сами программы ниже
        Proc& p = out[n++];
        p = {}; p.pid = i; p.idle = ti.idle; p.kind = 'K'; p.slot = -1; p.ticks = ti.ticks; p.run = ti.onCpu;
        strcpyN(p.name, ti.name && ti.name[0] ? ti.name : "(без имени)", sizeof(p.name));
        int slot = process::slotOfOwner(ti.owner);
        if (slot >= 0 && process::slotRunning(slot)) { p.kind = 'U'; p.slot = slot; p.bytes = process::slotSize(slot); strcpyN(p.name, process::slotName(slot), sizeof(p.name)); }
    }
    char* t = static_cast<char*>(heap::kmalloc(65536));
    if (!t) return n;
    int len = lx::listTasks(t, 65536);
    forLines(t, (u64)len, [&](const char* s, int l) {
        if (n >= max) return;
        int i = 0, pid = 0, tid = 0;
        while (i < l && s[i] >= '0' && s[i] <= '9') pid = pid * 10 + (s[i++] - '0');
        ++i; while (i < l && s[i] >= '0' && s[i] <= '9') tid = tid * 10 + (s[i++] - '0');
        ++i;
        if (pid != tid) return;
        Proc& p = out[n++]; p = {}; p.pid = pid; p.kind = 'L'; p.slot = -1;
        int k = 0;
        while (i < l && !(s[i] == ' ' && i + 1 < l && s[i + 1] == ' ') && k < 63) p.name[k++] = s[i++];
        p.name[k] = 0;
        while (i < l && s[i] == ' ') ++i;
        p.run = l - i > 2 && !strncmp(s + i, "ра", 4);
    });
    heap::kfree(t);
    return n;
}

constexpr int MAX_PROC = 512;
struct ProcTable {
    Proc* p = static_cast<Proc*>(heap::kmalloc(sizeof(Proc) * MAX_PROC)); int n = 0;
    ProcTable() { if (p) n = procList(p, MAX_PROC); }
    ~ProcTable() { if (p) heap::kfree(p); }
};

void cpuTime(u64 ticks, char* out, int cap) {
    u64 s = ticks / (pit::hz() ? pit::hz() : 1000);
    if (s >= 3600) sf(out, cap, "%lu:%02lu:%02lu", s / 3600, s / 60 % 60, s % 60); else sf(out, cap, "%lu:%02lu", s / 60, s % 60);
}

void xPs() {
    bool full = false, aux = false;
    for (int i = 1; i < g_argc; ++i) for (const char* c = g_argv[i]; *c; ++c) { if (*c == 'u') aux = true; if (*c == 'f' || *c == 'l') full = true; }
    ProcTable t;
    u64 up = pit::ticks() ? pit::ticks() : 1, mem = meminfo::total() ? meminfo::total() : 1;
    const char* me = g_rootShell ? "root" : g_login;
    if (aux) pf("%-10s%6s %4s %4s %8s %-5s%8s  %s\n", "USER", "PID", "%CPU", "%MEM", "RSS", "STAT", "TIME", "COMMAND");
    else if (full) pf("%-10s%6s %4s %8s  %s\n", "UID", "PID", "C", "TIME", "CMD");
    else pf("%6s %8s  %s\n", "PID", "TIME", "CMD");
    for (int i = 0; i < t.n; ++i) {
        const Proc& p = t.p[i];
        char tm[24]; if (p.kind == 'L') strcpyN(tm, "-", 2); else cpuTime(p.ticks, tm, 24);
        const char* user = p.kind == 'K' ? "root" : me;
        u64 pct = p.ticks * 1000 / up;
        char nm[72]; if (p.kind == 'K') sf(nm, 72, "[%s]", p.name); else strcpyN(nm, p.name, 72);
        if (aux) pf("%-10s%6d %2lu.%lu %2lu.%lu %8lu %-5s%8s  ", user, p.pid, pct / 10, pct % 10, p.bytes * 100 / mem, p.bytes * 1000 / mem % 10, p.bytes / 1024, p.run ? "R" : "S", tm);
        else if (full) pf("%-10s%6d %4lu %8s  ", user, p.pid, pct / 10, tm);
        else pf("%6d %8s  ", p.pid, tm);
        prc(p.kind == 'K' ? term::C_DIM : 0, nm); pr("\n");
    }
}

void upLine() {
    rtc::DateTime d = rtc::local(); u64 s = uptimeSec();
    pf(" %02d:%02d:%02d up ", d.hour, d.minute, d.second);
    if (s >= 86400) pf("%lu day%s, ", s / 86400, s / 86400 == 1 ? "" : "s");
    if (s >= 3600) pf("%2lu:%02lu", s / 3600 % 24, s / 60 % 60); else pf("%lu min", s / 60);
    pf(",  1 user,  load: %d%%\n", hw::loadNow());
}

void xUptime() {
    if (hasFlag("-p")) { u64 s = uptimeSec(); pr("up "); if (s >= 86400) pf("%lu days, ", s / 86400); if (s >= 3600) pf("%lu hours, ", s / 3600 % 24); pf("%lu minutes\n", s / 60 % 60); return; }
    if (hasFlag("-s")) { rtc::DateTime d = rtc::localFromEpoch(rtc::epoch() - uptimeSec()); pf("%d-%02d-%02d %02d:%02d:%02d\n", d.year, d.month, d.day, d.hour, d.minute, d.second); return; }
    upLine();
}

void xW() {
    if (streq(g_argv[0], "users")) { pf("%s\n", g_login); return; }
    rtc::DateTime d = rtc::localFromEpoch(rtc::epoch() - uptimeSec());
    if (streq(g_argv[0], "who")) { pf("%-12s tty1         %d-%02d-%02d %02d:%02d\n", g_login, d.year, d.month, d.day, d.hour, d.minute); return; }
    upLine();
    pf("%-12s %-8s %-8s %s\n%-12s %-8s %02d:%02d    %s\n", "USER", "TTY", "LOGIN@", "WHAT", g_login, "tty1", d.hour, d.minute, "ЫвакШелл");
}

// Снимок нагрузки за промежуток: сортировка по занятым тикам.
void topOnce(int rows, u64 ms) {
    ProcTable a;
    u64 t0 = pit::ticks();
    for (u64 w = 0; w < ms && !g_cancel; w += 50) sched::nap(50);
    ProcTable b;
    u64 dt = pit::ticks() - t0; if (!dt) dt = 1;
    upLine();
    char m1[16], m2[16], m3[16]; humanStr(meminfo::total(), m1); humanStr(meminfo::used(), m2); humanStr(meminfo::available(), m3);
    pf("Tasks: %d total   Mem: %s total, %s used, %s available\n\n", b.n, m1, m2, m3);
    prc(term::C_BOLD, "   PID USER       %CPU     RSS      TIME  COMMAND\n");
    for (int i = 0; i < b.n; ++i) {
        u64 was = 0;
        for (int k = 0; k < a.n; ++k) if (a.p[k].pid == b.p[i].pid && a.p[k].kind == b.p[i].kind) was = a.p[k].ticks;
        b.p[i].slot = (int)((b.p[i].ticks > was ? b.p[i].ticks - was : 0) * 1000 / dt);   // десятые доли процента
    }
    for (int r = 0; r < rows; ++r) {
        int best = -1;
        for (int i = 0; i < b.n; ++i) if (b.p[i].pid >= 0 && !b.p[i].idle && (best < 0 || b.p[i].slot > b.p[best].slot)) best = i;
        if (best < 0) break;
        Proc& p = b.p[best];
        char tm[24]; if (p.kind == 'L') strcpyN(tm, "-", 2); else cpuTime(p.ticks, tm, 24);
        pf("%6d %-10s %3d.%d %6luK %9s  %s\n", p.pid, p.kind == 'K' ? "root" : g_login, p.slot / 10, p.slot % 10, p.bytes / 1024, tm, p.name);
        p.pid = -1;
    }
}
void xTop() {
    int n = 1 << 30, delay = 2; bool batch = g_out != nullptr;
    for (int i = 1; i < g_argc; ++i) {
        if (streq(g_argv[i], "-n") && i + 1 < g_argc) parseNum(g_argv[++i], n);
        else if (streq(g_argv[i], "-d") && i + 1 < g_argc) parseNum(g_argv[++i], delay);
        else if (streq(g_argv[i], "-b")) batch = true;
        else if (streq(g_argv[i], "-bn1")) { batch = true; n = 1; }
    }
    if (g_out && n > 100) n = 1;
    if (delay < 1) delay = 1;
    if (delay > 3600) delay = 3600;
    constexpr int rows = 20;
    for (int k = 0; k < n && !g_cancel; ++k) {
        // Сначала замер, потом вывод, иначе экран мигал бы пустым.
        Sink frame; Sink* was = g_out; g_out = &frame;
        topOnce(batch ? MAX_PROC : rows, (u64)(k ? delay * 1000 : 500));
        g_out = was;
        if (g_cancel) { sinkFree(frame); return; }
        if (!batch) { g_sbLen = 0; g_sb[0] = 0; term::clear(); }
        if (frame.d) prN(frame.d, frame.n);
        if (!batch && n > 1) prc(term::C_DIM, "Ctrl+C - выйти\n");
        sinkFree(frame);
    }
}

const char* mountPoint(int dev, int idx) {
    static char at[96];
    for (int i = 0; i < mount::MAX_MOUNTS; ++i) {
        const mount::Mounted* m = mount::at(i);
        if (m && m->used && m->dev == dev && m->partIndex == idx) { sf(at, sizeof(at), "/media/%s", m->name); return at; }
    }
    return "";
}

void xLsblkLinux() {
    bool fsCols = hasFlag("-f"), any = false;
    if (fsCols) pf("%-14s%-9s%-22s%s\n", "NAME", "FSTYPE", "LABEL", "MOUNTPOINTS");
    else pf("%-14s%-8s%3s%8s %3s %-5s%s\n", "NAME", "MAJ:MIN", "RM", "SIZE", "RO", "TYPE", "MOUNTPOINTS");
    for (int d = 0; d < blk::MAX_DEV; ++d) {
        blk::Info inf = blk::info(d);
        if (!inf.present) continue;
        any = true;
        part::Part* ps = static_cast<part::Part*>(heap::kmalloc(sizeof(part::Part) * part::MAX_PARTS));
        if (!ps) return;
        int np = part::scan(d, ps, part::MAX_PARTS);
        for (int i = -1; i < np; ++i) {
            if (i >= 0 && ps[i].index <= 0) continue;
            int idx = i < 0 ? 0 : ps[i].index;
            char nm[16], shown[24], sz[16]; procfs::devName(d, idx, nm);
            bool last = i >= 0; for (int k = i + 1; i >= 0 && k < np; ++k) if (ps[k].index > 0) last = false;
            sf(shown, sizeof(shown), "%s%s", i < 0 ? "" : last ? "└─" : "├─", nm);
            u64 bytes = (i < 0 ? inf.sectors : ps[i].count) * 512; humanStr(bytes, sz);
            const char* at = mountPoint(d, idx);
            if (i >= 0 && ps[i].yvak && d == blk::systemDev()) at = "/";
            else if (i >= 0 && d == blk::systemDev() && mount::homeOnDisk() && ps[i].name[0] && streq(ps[i].name, mount::homeLabel())) at = "/home";
            const char* label = i < 0 ? inf.model : ps[i].name;
            if (fsCols) {
                const char* t = i < 0 ? "" : fsShort(ps[i].fs);
                if (i < 0) for (int k = 0; k < np; ++k) if (ps[k].index <= 0) t = fsShort(ps[k].fs);
                pf("%-14s%-9s%-22s%s\n", shown, t, label, at);
            } else {
                char mm[16]; int major = d >= blk::LOOP_BASE ? 7 : d >= blk::NVME_BASE ? 259 : 8;
                sf(mm, 16, "%d:%d", major, (major == 8 ? d : d >= blk::LOOP_BASE ? d - blk::LOOP_BASE : d - blk::NVME_BASE) * 16 + idx);
                pf("%-14s%-8s%3d%8s %3d %-5s%s\n", shown, mm, inf.kind == blk::K_USB, sz, inf.kind == blk::K_LOOP, i >= 0 ? "part" : inf.kind == blk::K_LOOP ? "loop" : "disk", at);
            }
        }
        heap::kfree(ps);
    }
    if (!any) prc(term::C_WARN, "дисков нет, файлы живут только в памяти\n");
}

void xFdisk() {
    bool blkid = streq(g_argv[0], "blkid");
    if (!blkid && !hasFlag("-l")) { pr("fdisk -l   показать диски и разделы. Размечать отсюда нельзя, для этого есть Установка.\n"); g_status = 1; return; }
    part::Part* ps = static_cast<part::Part*>(heap::kmalloc(sizeof(part::Part) * part::MAX_PARTS));
    if (!ps) return;
    for (int d = 0; d < blk::MAX_DEV; ++d) {
        blk::Info inf = blk::info(d);
        if (!inf.present) continue;
        char nm[16], sz[16]; int np = part::scan(d, ps, part::MAX_PARTS);
        if (!blkid) {
            procfs::devName(d, 0, nm); humanStr(inf.sectors * 512, sz);
            prc(term::C_BOLD, "Disk "); pf("/dev/%s: %s, %lu bytes, %lu sectors\nDisk model: %s\nSector size: 512 / %u\nDisklabel type: %s\n\n", nm, sz, inf.sectors * 512, inf.sectors, inf.model, inf.native ? inf.native : 512u, part::tableName(d));
            if (np) pf("%-18s%12s%12s%12s%8s  %s\n", "Device", "Start", "End", "Sectors", "Size", "Type");
        }
        for (int i = 0; i < np; ++i) {
            procfs::devName(d, ps[i].index > 0 ? ps[i].index : 0, nm);
            if (blkid) { if (!fsShort(ps[i].fs)[0]) continue; pf("/dev/%s: PARTLABEL=\"%s\" TYPE=\"%s\"\n", nm, ps[i].name, fsShort(ps[i].fs)); continue; }
            humanStr(ps[i].count * 512, sz);
            char dn[24]; sf(dn, sizeof(dn), "/dev/%s", nm);
            pf("%-18s%12lu%12lu%12lu%8s  %s\n", dn, ps[i].first, ps[i].first + ps[i].count - 1, ps[i].count, sz, ps[i].esp ? "EFI System" : ps[i].yvak ? "ЫвакОС" : vol::fsName(ps[i].fs));
        }
        if (!blkid) pr("\n");
    }
    heap::kfree(ps);
}

void xMount() {
    const char* what = nullptr;
    for (int i = 1; i < g_argc; ++i) {
        if ((streq(g_argv[i], "-o") || streq(g_argv[i], "-t")) && i + 1 < g_argc) { ++i; continue; }
        if (g_argv[i][0] != '-' && !what) what = g_argv[i];
    }
    if (!what) {
        fs::Node* m = fs::lookup("/proc/mounts", nullptr);
        if (m) fs::load(m);
        if (m && m->data) forLines(m->data, m->size, [](const char* s, int n) {
            // "что где тип ключи 0 0" -> "что on где type тип (ключи)"
            const char* f[4]; int l[4]; int k = 0, i = 0;
            while (k < 4 && i < n) { f[k] = s + i; int b = i; while (i < n && s[i] != ' ') ++i; l[k++] = i - b; ++i; }
            if (k < 4) return;
            prN(f[0], (u64)l[0]); pr(" on "); prN(f[1], (u64)l[1]); pr(" type "); prN(f[2], (u64)l[2]); pr(" ("); prN(f[3], (u64)l[3]); pr(")\n");
        });
        return;
    }
    if (!strncmp(what, "/dev/", 5) || streq(what, "-a")) { mount::refresh(); pr("диски подключаются сами, смотрите в /media (команда lsblk)\n"); return; }
    fs::Node* f = fs::resolve(what, g_cwd);
    if (!f || f->isDir) { fail(32, "%s: нет такого файла", what); return; }
    if (!canRead(f, "mount", what)) { g_status = 32; return; }
    char path[256], name[64]; const char* err = "";
    fs::pathOf(f, path, sizeof(path));
    if (!mount::mountImage(path, name, sizeof(name), err)) { fail(32, "%s: %s", what, err); return; }
    pf("%s подключён в /media/%s\n", what, name);
}

void xUmount() {
    const char* a = argN(0);
    if (!a) { pr("umount <папка в /media или /dev/устройство>\n"); g_status = 1; return; }
    fs::Node* f = fs::resolve(a, g_cwd);
    int idx = -1;
    for (int i = 0; i < mount::MAX_MOUNTS && idx < 0; ++i) {
        const mount::Mounted* m = mount::at(i);
        if (!m || !m->used) continue;
        char d[24], nm[16]; procfs::devName(m->dev, m->partIndex, nm); sf(d, sizeof(d), "/dev/%s", nm);
        if (m->root == f || streq(m->name, a) || streq(d, a)) idx = i;
    }
    if (idx < 0) { fail(32, "%s: не подключено", a); return; }
    if (fs::isAncestor(mount::at(idx)->root, g_cwd)) { fail(32, "%s: занято, вы сейчас в этой папке", a); return; }
    if (!mount::eject(idx)) fail(32, "%s: не отключается", a);
}

void xLscpu() {
    const hw::Cpu& c = hw::cpu();
    int cores = c.cores > 0 ? c.cores : 1, th = c.threads > 0 ? c.threads : 1;
    pf("%-24s%s\n%-24s%s\n%-24s%d\n", "Architecture:", "x86_64", "Byte Order:", "Little Endian", "CPU(s):", th);
    pf("%-24s%s\n%-24s%s\n", "Vendor ID:", c.vendor, "Model name:", c.brand);
    pf("%-24s%u\n%-24s%u\n%-24s%u\n", "CPU family:", c.family, "Model:", c.model, "Stepping:", c.stepping);
    pf("%-24s%d\n%-24s%d\n%-24s%lu\n", "Thread(s) per core:", th / cores ? th / cores : 1, "Core(s) per socket:", cores, "CPU MHz:", c.tscHz / 1000000);
    if (c.hypervisor) pf("%-24s%s\n", "Hypervisor vendor:", c.hvVendor);
    pf("%-24s%u KiB\n%-24s%u KiB\n%-24s%u KiB\n%-24s%u KiB\n%-24s", "L1d cache:", c.l1d, "L1i cache:", c.l1i, "L2 cache:", c.l2, "L3 cache:", c.l3, "Flags:");
    struct F { bool on; const char* n; } fl[] = { { c.sse, "sse" }, { c.sse2, "sse2" }, { c.sse42, "sse4_2" }, { c.avx, "avx" }, { c.avx2, "avx2" }, { c.avx512, "avx512f" }, { c.aes, "aes" }, { c.sha, "sha_ni" }, { c.rdrand, "rdrand" }, { c.htt, "ht" }, { c.hypervisor, "hypervisor" }, { c.invariantTsc, "constant_tsc" } };
    for (auto& f : fl) if (f.on) pf("%s ", f.n);
    pr("\n");
}

void xNproc() { pf("%d\n", hw::cpu().threads > 0 ? hw::cpu().threads : 1); }
void xArch() { pr("x86_64\n"); }

const char* hostName() {
    static char h[64]; h[0] = 0;
    fs::Node* f = fs::resolve("/etc/hostname", nullptr);
    if (f && f->data) for (u64 i = 0; i < f->size && i < 63 && f->data[i] > ' '; ++i) { h[i] = f->data[i]; h[i + 1] = 0; }
    return h[0] ? h : "yvakos";
}

void xUnameLinux() {
    bool s = false, n = false, r = false, v = false, m = false, o = false;
    if (g_argc < 2) s = true;
    for (int i = 1; i < g_argc; ++i) for (const char* p = g_argv[i] + (g_argv[i][0] == '-'); *p; ++p)
        switch (*p) { case 'a': s = n = r = v = m = o = true; break; case 's': s = true; break; case 'n': n = true; break; case 'r': r = true; break;
                      case 'v': v = true; break; case 'm': case 'p': case 'i': m = true; break; case 'o': o = true; break; default: fail(1, "неизвестный ключ -%c", *p); return; }
    bool first = true;
    auto put = [&](bool on, const char* t) { if (!on) return; if (!first) pr(" "); pr(t); first = false; };
    put(s, YDRO_LATIN); put(n, hostName()); put(r, YDRO_VERSION); put(v, YVAK_VERSION_FULL); put(m, "x86_64"); put(o, "ЫвакОС");
    pr("\n");
}

void xDmidecode() {
    const smbios::Info& i = board::info();
    if (!board::known()) { fail(1, "компьютер не отдал таблицу SMBIOS"); return; }
    pf("BIOS Information\n        Vendor: %s\n        Version: %s\n\n", i.biosVendor, i.biosVersion);
    pf("System Information\n        Manufacturer: %s\n        Product Name: %s\n        Version: %s\n        Family: %s\n\n", i.sysVendor, i.product, i.version, i.family);
    pf("Base Board Information\n        Manufacturer: %s\n        Product Name: %s\n\nChassis Information\n        Type: %d\n", i.boardVendor, i.boardName, i.chassis);
}

void xVmstat() {
    int delay = toInt(argN(0), 0), count = toInt(argN(1), delay ? 1 << 30 : 1);
    pf("procs %35s cpu\n r  b %10s %10s %10s   us id\n", "memory", "free", "cache", "used");
    for (int k = 0; k < count && !g_cancel; ++k) {
        if (k) for (int i = 0; i < delay * 20 && !g_cancel; ++i) sched::nap(50);
        int run = 0; ProcTable t; for (int i = 0; i < t.n; ++i) run += t.p[i].run;
        int l = hw::loadNow();
        pf("%2d  0 %10lu %10lu %10lu  %3d %3d\n", run, pmm::freeBytes() / 1024, meminfo::cache() / 1024, meminfo::used() / 1024, l, 100 - l);
    }
}

bool killProc(const Proc& p) {
    if (p.kind == 'U') { process::kill(p.slot); return true; }
    if (p.kind == 'L') { lx::kill(p.pid); return true; }
    return false;
}

void xKillLinux() {
    if (hasFlag("-l")) { pr("1 HUP  2 INT  3 QUIT  9 KILL  15 TERM\n"); return; }
    bool done = false;
    for (int i = 1; i < g_argc; ++i) {
        const char* a = g_argv[i];
        if (streq(a, "-s") && i + 1 < g_argc) { ++i; continue; }
        if (a[0] == '-') continue;
        int pid;
        if (parseNum(a, pid)) {
            ProcTable t; const Proc* p = nullptr;
            for (int k = 0; k < t.n; ++k) if (t.p[k].pid == pid && (!p || t.p[k].kind != 'K')) p = &t.p[k];
            if (p && killProc(*p)) { done = true; continue; }
            // Как раньше: маленькое число - ещё и номер окна из команды windows.
            if (p && pid > deskapi::windowCount()) { fail(1, "(%d) %s: это часть ядра, её снимать нельзя", pid, p->name); done = true; continue; }
        }
        if (g_argc == 2) break;
        fail(1, "(%s) нет такого процесса", a); done = true;
    }
    if (!done) xKill();
}

void xPgrep() {
    const char* cmd = g_argv[0]; bool pg = streq(cmd, "pgrep"), exact = streq(cmd, "killall") || streq(cmd, "pidof") || hasFlag("-x"), list = hasFlag("-l") || hasFlag("-a");
    const char* a = nullptr;
    for (int i = 1; i < g_argc; ++i) if (g_argv[i][0] != '-') a = g_argv[i];
    if (!a) { pf("%s <имя программы>\n", cmd); g_status = 2; return; }
    ProcTable t; int hits = 0; bool pidof = streq(cmd, "pidof");
    for (int i = 0; i < t.n; ++i) {
        const Proc& p = t.p[i];
        if (exact ? !streq(p.name, a) : findCi(p.name, (int)strlen(p.name), a, true) < 0) continue;
        if (pidof) { pf(hits ? " %d" : "%d", p.pid); ++hits; }
        else if (pg) { pf(list ? "%d %s\n" : "%d\n", p.pid, p.name); ++hits; }
        else if (killProc(p)) ++hits;
    }
    if (pidof && hits) pr("\n");
    if (!hits) { if (pg || pidof) g_status = 1; else fail(1, "%s: такой программы нет", a); }
}

void xLast() {
    rtc::DateTime d = rtc::localFromEpoch(rtc::epoch() - uptimeSec());
    pf("%-10s tty1    %02d.%02d.%d %02d:%02d   ещё в системе\nreboot     система %02d.%02d.%d %02d:%02d   работает\n", g_login, d.day, d.month, d.year, d.hour, d.minute, d.day, d.month, d.year, d.hour, d.minute);
}

void xLsmod() {
    // Модулей у нас нет: всё в одном ядре. Показываем, что из драйверов занято делом.
    pf("%-20s %s\n", "Драйвер", "Что обслуживает");
    for (int i = 0; i < net::ifCount(); ++i) pf("%-20s %s\n", net::ifAt(i)->name, net::ifAt(i)->desc);
    for (int d = 0; d < blk::MAX_DEV; ++d) { blk::Info f = blk::info(d); char n[16]; if (f.present) { procfs::devName(d, 0, n); pf("%-20s %s, %s\n", n, blk::kindName(f.kind), f.model); } }
    pf("%-20s %s\n", "звук", audio::deviceName());
}
