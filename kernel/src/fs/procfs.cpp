// ЫвакОС - /proc и /dev.
#include "procfs.hpp"
#include "../version.hpp"
#include "mount.hpp"
#include "part.hpp"
#include "../drivers/blk.hpp"
#include "../drivers/hwinfo.hpp"
#include "../mem/heap.hpp"
#include "../mem/pmm.hpp"
#include "../cpu/pit.hpp"
#include "../sched/sched.hpp"
#include "../lib/string.h"

namespace yvak::procfs {
using namespace yvak;
using fs::Node;

namespace {
struct Buf {
    char* d; u64 n = 0, cap;
    explicit Buf(u64 c) : d(static_cast<char*>(heap::kmalloc(c))), cap(d ? c : 0) {}
    ~Buf() { if (d) heap::kfree(d); }
    Buf& s(const char* t) { while (t && *t && n < cap) d[n++] = *t++; return *this; }
    Buf& c(char ch) { if (n < cap) d[n++] = ch; return *this; }
    Buf& u(u64 v, int width = 0) {
        char t[24]; int k = 0;
        do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
        for (int i = k; i < width; ++i) c(' ');
        while (k) c(t[--k]);
        return *this;
    }
    Buf& fix2(u64 hundredths) { u(hundredths / 100).c('.'); u64 f = hundredths % 100; return c((char)('0' + f / 10)).c((char)('0' + f % 10)); }
};

Node* child(Node* dir, const char* name) {
    for (Node* c = dir->firstChild; c; c = c->nextSibling) if (!strcmp(c->name, name)) return c;
    return nullptr;
}

Node* ent(Node* dir, const char* name, bool isDir, u16 mode, u16 gid = 0) {
    Node* n = child(dir, name);
    if (!n) n = fs::attachNode(dir, name, isDir);
    if (!n) return nullptr;
    n->flags = fs::NF_VOLATILE | fs::NF_VIRTUAL;
    n->mode = mode; n->uid = 0; n->gid = gid;
    return n;
}

void setData(Node* f, const char* data, u64 len) {
    if (f->data) heap::kfree(f->data);
    f->data = nullptr; f->size = f->cap = 0;
    if (!len) return;
    f->data = static_cast<char*>(heap::kmalloc(len));
    if (!f->data) return;
    memcpy(f->data, data, len);
    f->size = f->cap = len;
    f->mtime = fs::nowStamp();
}

u64 g_rnd = 0;
u64 rnd() {
    if (!g_rnd) { u32 lo, hi; asm volatile("rdtsc" : "=a"(lo), "=d"(hi)); g_rnd = ((u64)hi << 32 | lo) ^ 0x9E3779B97F4A7C15ull; }
    g_rnd ^= g_rnd << 13; g_rnd ^= g_rnd >> 7; g_rnd ^= g_rnd << 17;
    return g_rnd;
}

bool isProc(Node* d) { return d && d->parent == fs::root() && !strcmp(d->name, "proc"); }
bool isDev(Node* d) { return d && d->parent == fs::root() && !strcmp(d->name, "dev"); }

int toInt(const char* s) {
    int v = 0;
    if (!*s) return -1;
    for (; *s; ++s) { if (*s < '0' || *s > '9') return -1; v = v * 10 + (*s - '0'); }
    return v;
}

u64 uptimeHund() { u64 hz = pit::hz() ? pit::hz() : 1000; return pit::ticks() * 100 / hz; }

const char* fsType(int t) {
    switch (t) { case vol::FS_FAT12: case vol::FS_FAT16: case vol::FS_FAT32: return "vfat"; case vol::FS_EXFAT: return "exfat"; case vol::FS_NTFS: return "ntfs"; case vol::FS_EXT: return "ext4";
        case vol::FS_ISO: return "iso9660"; case vol::FS_BTRFS: return "btrfs"; case vol::FS_XFS: return "xfs"; default: return "unknown"; }
}

void cpuinfo(Buf& b) {
    const hw::Cpu& c = hw::cpu();
    int n = c.threads > 0 ? c.threads : 1;
    for (int i = 0; i < n; ++i) {
        b.s("processor\t: ").u((u64)i).s("\nvendor_id\t: ").s(c.vendor);
        b.s("\ncpu family\t: ").u(c.family).s("\nmodel\t\t: ").u(c.model);
        b.s("\nmodel name\t: ").s(c.brand).s("\nstepping\t: ").u(c.stepping);
        b.s("\ncpu MHz\t\t: ").u(c.tscHz / 1000000).s(".000");
        b.s("\ncache size\t: ").u((c.l3 ? c.l3 : c.l2)).s(" KB");
        b.s("\ncpu cores\t: ").u((u64)(c.cores > 0 ? c.cores : 1));
        b.s("\nflags\t\t: fpu tsc");
        if (c.sse) b.s(" sse"); if (c.sse2) b.s(" sse2"); if (c.sse42) b.s(" sse4_2");
        if (c.avx) b.s(" avx"); if (c.avx2) b.s(" avx2"); if (c.avx512) b.s(" avx512f");
        if (c.aes) b.s(" aes"); if (c.sha) b.s(" sha_ni"); if (c.rdrand) b.s(" rdrand");
        if (c.htt) b.s(" ht"); if (c.hypervisor) b.s(" hypervisor"); if (c.invariantTsc) b.s(" constant_tsc");
        b.s("\n\n");
    }
}

void meminfo(Buf& b) {
    u64 tot = pmm::totalBytes() / 1024, fr = pmm::freeBytes() / 1024;
    b.s("MemTotal:       ").u(tot, 8).s(" kB\n");
    b.s("MemFree:        ").u(fr, 8).s(" kB\n");
    b.s("MemAvailable:   ").u(fr, 8).s(" kB\n");
    b.s("Buffers:        ").u(0, 8).s(" kB\n");
    b.s("Cached:         ").u(0, 8).s(" kB\n");
    b.s("Slab:           ").u(heap::usedBytes() / 1024, 8).s(" kB\n");
    b.s("SwapTotal:      ").u(0, 8).s(" kB\n");
    b.s("SwapFree:       ").u(0, 8).s(" kB\n");
}

int threads() {
    int n = 0;
    for (int i = 0; i < sched::maxThreads(); ++i) { sched::ThreadInfo ti; if (sched::info(i, &ti) && ti.used) ++n; }
    return n;
}

void mounts(Buf& b) {
    char d[16];
    int sys = blk::systemDev();
    int yp = 0;
    if (sys >= 0) {
        part::Part ps[part::MAX_PARTS];
        int np = part::scan(sys, ps, part::MAX_PARTS);
        for (int i = 0; i < np; ++i) if (ps[i].yvak) yp = ps[i].index;
        devName(sys, yp, d);
        b.s("/dev/").s(d).s(" / yvakfs rw 0 0\n");
    }
    b.s("proc /proc proc rw,nosuid,nodev,noexec 0 0\n");
    b.s("devtmpfs /dev devtmpfs rw,nosuid 0 0\n");
    b.s("tmpfs /tmp tmpfs rw,nosuid,nodev 0 0\n");
    b.s("tmpfs /run tmpfs rw,nosuid,nodev 0 0\n");
    for (int i = 0; i < mount::count(); ++i) {
        const mount::Mounted* m = mount::at(i);
        if (!m) continue;
        devName(m->dev, m->partIndex, d);
        b.s("/dev/").s(d).s(" /media/").s(m->name).c(' ').s(fsType(m->v->type)).c(' ');
        b.s(m->v->writable() ? "rw" : "ro").s(",nosuid,nodev 0 0\n");
    }
}

u64 major(int dev) { return dev >= blk::LOOP_BASE ? 7 : dev >= blk::NVME_BASE ? 259 : 8; }
u64 minorOf(int dev, int part) {
    if (dev >= blk::LOOP_BASE) return (u64)(dev - blk::LOOP_BASE);
    if (dev >= blk::NVME_BASE) return (u64)(dev - blk::NVME_BASE) * 16 + (u64)part;
    int rank = 0;
    for (int d = 0; d < dev; ++d) if (blk::info(d).present) ++rank;
    return (u64)rank * 16 + (u64)part;
}

void partitions(Buf& b) {
    b.s("major minor  #blocks  name\n\n");
    for (int dv = 0; dv < blk::MAX_DEV; ++dv) {
        blk::Info inf = blk::info(dv);
        if (!inf.present) continue;
        char d[16]; devName(dv, 0, d);
        b.u(major(dv), 5).u(minorOf(dv, 0), 6).u(inf.sectors / 2, 11).c(' ').s(d).c('\n');
        part::Part ps[part::MAX_PARTS];
        int np = part::scan(dv, ps, part::MAX_PARTS);
        for (int i = 0; i < np; ++i) {
            if (ps[i].index <= 0) continue;
            devName(dv, ps[i].index, d);
            b.u(major(dv), 5).u(minorOf(dv, ps[i].index), 6).u(ps[i].count / 2, 11).c(' ').s(d).c('\n');
        }
    }
}

void fillProc(Node* f) {
    Buf b(16384);
    if (!b.d) return;
    const char* n = f->name;
    if (!strcmp(n, "cpuinfo")) cpuinfo(b);
    else if (!strcmp(n, "meminfo")) meminfo(b);
    else if (!strcmp(n, "uptime")) { u64 u = uptimeHund(); b.fix2(u).c(' ').fix2(u * (100 - hw::live().loadPct) / 100).c('\n'); }
    else if (!strcmp(n, "version")) b.s("YvakOS version " YVAK_VERSION " (clang) #1 SMP\n");
    else if (!strcmp(n, "loadavg")) { u64 l = hw::live().loadPct; b.fix2(l).c(' ').fix2(l).c(' ').fix2(l).s(" 1/").u((u64)threads()).s(" 0\n"); }
    else if (!strcmp(n, "mounts")) mounts(b);
    else if (!strcmp(n, "partitions")) partitions(b);
    else if (!strcmp(n, "filesystems")) b.s("nodev\tproc\nnodev\tdevtmpfs\nnodev\ttmpfs\n\tyvakfs\n\tvfat\n\texfat\n\text4\n\tntfs\n\tbtrfs\n\txfs\n\tiso9660\n");
    else if (!strcmp(n, "cmdline")) b.s("BOOT_IMAGE=/boot/yvak quiet\n");
    else if (!strcmp(n, "hostname")) b.s("yvakos\n");
    setData(f, b.d, b.n);
}

void fillPid(Node* f, int id) {
    sched::ThreadInfo ti;
    if (!sched::info(id, &ti) || !ti.used) return;
    Buf b(2048);
    if (!b.d) return;
    const char* nm = ti.name ? ti.name : "?";
    if (!strcmp(f->name, "comm")) b.s(nm).c('\n');
    else if (!strcmp(f->name, "cmdline")) b.s(nm);
    else if (!strcmp(f->name, "status")) {
        b.s("Name:\t").s(nm).s("\nState:\t").s(id == sched::current() ? "R (running)" : "S (sleeping)");
        b.s("\nTgid:\t").u((u64)id).s("\nPid:\t").u((u64)id).s("\nPPid:\t0\nUid:\t0\t0\t0\t0\nGid:\t0\t0\t0\t0\n");
        b.s("Threads:\t1\nKernel:\t").s(ti.owner ? "no" : "yes").s("\n");
    } else if (!strcmp(f->name, "stat")) {
        b.u((u64)id).s(" (").s(nm).s(") S 0 ").u((u64)id).s(" 0 0 0 0 0 0 0 0 ").u(ti.ticks).s(" 0 0 0 20 0 1 0 0\n");
    }
    setData(f, b.d, b.n);
}

const char* const PROC_FILES[] = { "cpuinfo", "meminfo", "uptime", "version", "loadavg", "mounts",
                                   "partitions", "filesystems", "cmdline", "hostname" };
const char* const PID_FILES[] = { "status", "comm", "cmdline", "stat" };

Node* pidDir(Node* proc, int id) {
    char nm[12]; Buf t(12); t.u((u64)id); int k = (int)(t.n < 11 ? t.n : 11);
    memcpy(nm, t.d, (u64)k); nm[k] = 0;
    Node* d = ent(proc, nm, true, 0555);
    if (d) for (const char* f : PID_FILES) ent(d, f, false, 0444);
    return d;
}

struct DevEnt { const char* name; u16 mode; u16 gid; };
const DevEnt DEVS[] = {
    { "null",    fs::M_CHR | 0666, 0 }, { "zero", fs::M_CHR | 0666, 0 },
    { "random",  fs::M_CHR | 0666, 0 }, { "urandom", fs::M_CHR | 0666, 0 },
    { "tty",     fs::M_CHR | 0666, 5 }, { "console", fs::M_CHR | 0600, 0 },
    { "fb0",     fs::M_CHR | 0660, 44 },
};

void fillDev(Node* f) {
    const char* n = f->name;
    if (!strcmp(n, "zero") || !strcmp(n, "random") || !strcmp(n, "urandom")) {
        char buf[4096];
        bool z = n[0] == 'z';
        for (int i = 0; i < 4096; i += 8) { u64 r = z ? 0 : rnd(); memcpy(buf + i, &r, 8); }
        setData(f, buf, sizeof(buf));
    }
}

void refreshDev(Node* dev) {
    for (auto& d : DEVS) ent(dev, d.name, false, d.mode, d.gid);
    static u32 seenGen = ~0u;
    static bool devsMade = false;
    if (seenGen == blk::generation() && devsMade) return;
    seenGen = blk::generation();
    devsMade = true;
    for (Node* c = dev->firstChild; c;) {
        Node* nx = c->nextSibling;
        if ((c->mode & fs::M_TYPE) == fs::M_BLK) { c->flags |= fs::NF_GONE; fs::detachNode(c); }
        c = nx;
    }
    for (int dv = 0; dv < blk::MAX_DEV; ++dv) {
        if (!blk::info(dv).present) continue;
        char d[16]; devName(dv, 0, d);
        ent(dev, d, false, fs::M_BLK | 0660, 6);
        part::Part ps[part::MAX_PARTS];
        int np = part::scan(dv, ps, part::MAX_PARTS);
        for (int i = 0; i < np; ++i) if (ps[i].index > 0) { devName(dv, ps[i].index, d); ent(dev, d, false, fs::M_BLK | 0660, 6); }
    }
}

void refreshProc(Node* proc) {
    for (const char* f : PROC_FILES) ent(proc, f, false, 0444);
    for (int i = 0; i < sched::maxThreads(); ++i) {
        sched::ThreadInfo ti;
        if (sched::info(i, &ti) && ti.used) pidDir(proc, i);
    }
    for (Node* c = proc->firstChild; c;) {
        Node* nx = c->nextSibling;
        int id = c->isDir ? toInt(c->name) : -1;
        sched::ThreadInfo ti;
        if (id >= 0 && (!sched::info(id, &ti) || !ti.used)) { c->flags |= fs::NF_GONE; fs::detachNode(c); }
        c = nx;
    }
}
}

void devName(int dev, int part, char* out) {
    int k = 0;
    if (dev >= blk::NVME_BASE) {                // имена как в Linux: nvme0n1p2, loop0p1
        bool nv = dev < blk::LOOP_BASE;
        for (const char* s = nv ? "nvme" : "loop"; *s; ++s) out[k++] = *s;
        out[k++] = (char)('0' + dev - (nv ? blk::NVME_BASE : blk::LOOP_BASE));
        if (nv) { out[k++] = 'n'; out[k++] = '1'; }
        if (part > 0) { out[k++] = 'p'; if (part >= 10) out[k++] = (char)('0' + part / 10); out[k++] = (char)('0' + part % 10); }
        out[k] = 0;
        return;
    }
    int rank = 0;
    for (int d = 0; d < dev && d < blk::MAX_DEV; ++d) if (blk::info(d).present) ++rank;
    out[k++] = 's'; out[k++] = 'd'; out[k++] = (char)('a' + rank);
    if (part > 0) { if (part >= 10) out[k++] = (char)('0' + part / 10); out[k++] = (char)('0' + part % 10); }
    out[k] = 0;
}

void refresh(Node* dir) {
    if (isProc(dir)) refreshProc(dir);
    else if (isDev(dir)) refreshDev(dir);
}

void lookup(Node* dir, const char* name) {
    if (isProc(dir)) {
        for (const char* f : PROC_FILES) if (!strcmp(f, name)) { Node* n = ent(dir, name, false, 0444); if (n) fillProc(n); return; }
        int id = toInt(name);
        sched::ThreadInfo ti;
        if (id >= 0 && sched::info(id, &ti) && ti.used) pidDir(dir, id);
        return;
    }
    if (isDev(dir)) {
        refreshDev(dir);
        if (Node* n = child(dir, name)) fillDev(n);
        return;
    }
    if (isProc(dir->parent)) {
        int id = toInt(dir->name);
        if (Node* n = child(dir, name)) if (id >= 0) fillPid(n, id);
    }
}

bool write(Node* f, const char* data, u64 len) {
    (void)data; (void)len;
    if (!f->parent || !isDev(f->parent)) return false;
    return !strcmp(f->name, "null") || !strcmp(f->name, "zero");
}
}
