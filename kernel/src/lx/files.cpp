// ЫвакОС - файлы для программ Linux: таблица дескрипторов и открытые файлы, чтение и
// запись через нашу ФС (fs::), stat и statx, каталоги (getdents64), ссылки, /dev и самое
// нужное из /proc. Пути разбирает path.cpp, каналы и eventfd - ipc.cpp.
#include "internal.hpp"
#include "procfs.hpp"
#include "../fs/linuxpack.hpp"
#include "../desk/applist.hpp"
#include "path.hpp"
#include "../fs/ramfs.hpp"
#include "../fs/writeback.hpp"
#include "../mem/heap.hpp"
#include "../net/tls.hpp"
#include "../net/net.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"
#include "../lib/klog.hpp"

namespace yvak::lx {
namespace {
constexpr int O_ACCMODE = 3, O_WRONLY = 1, O_CREAT = 0x40, O_EXCL = 0x80, O_TRUNC = 0x200,
              O_APPEND = 0x400, O_DIRECTORY = 0x10000, O_NOFOLLOW = 0x20000, O_CLOEXEC = 0x80000;
constexpr int AT_EMPTY_PATH = 0x1000, AT_REMOVEDIR = 0x200, AT_SYMLINK_NOFOLLOW = 0x100;
constexpr i64 UNIX_2000 = 946684800;
constexpr u64 IO_CHUNK = 64 * 1024;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
u64 inoOf(const void* n) { return (reinterpret_cast<u64>(n) >> 4) & 0xFFFFFFFFFFull; }

struct Meta { u32 mode; u64 size, ino, mtime; u64 rdev; };

bool metaNode(fs::Node* n, Meta& m, bool asLink) {
    if (!n) return false;
    char t[PATH_CAP];
    int tl = asLink ? linkTarget(n, t, PATH_CAP) : -1;
    m.mode = n->isDir ? 0040755 : tl >= 0 ? 0120777 : 0100755;
    m.size = n->isDir ? 4096 : tl >= 0 ? (u64)tl : fs::sizeOf(n);
    m.ino = inoOf(n);
    m.mtime = (u64)n->mtime + UNIX_2000;
    m.rdev = 0;
    return true;
}

// Терминал: /dev/pts/0, устройство 136:0.
constexpr u64 TTY_RDEV = 0x8800;
constexpr u64 TTY_INO = 5;

// Страницы Ындекса для WebKit (yvak://home и др.), см. yvakwin.h.
constexpr char PAGE_DIR[] = "/dev/yvak/page/";

// Виртуальные файлы: /dev/* и /proc/*. 0 - не наш путь, 1 - устройство, 2 - текст.
int virtualKind(const char* lp, u8& kind) {
    if (!strcmp(lp, "/dev/null")) { kind = FD_NULL; return 1; }
    if (!strcmp(lp, "/dev/zero")) { kind = FD_ZERO; return 1; }
    if (!strcmp(lp, "/dev/urandom") || !strcmp(lp, "/dev/random")) { kind = FD_RANDOM; return 1; }
    if (!strcmp(lp, "/dev/stdout") || !strcmp(lp, "/dev/stderr") || !strcmp(lp, "/dev/console")) { kind = FD_TTY_OUT; return 1; }
    // /dev/tty и /dev/pts/N - терминал программы на чтение и запись (libuv переоткрывает его).
    if (!strcmp(lp, "/dev/stdin") || !strcmp(lp, "/dev/tty") || (!strncmp(lp, "/dev/pts/", 9) && lp[9] >= '0' && lp[9] <= '9')) {
        kind = FD_TTY_IN;
        return 1;
    }
    if (!strncmp(lp, PAGE_DIR, sizeof(PAGE_DIR) - 1) && lp[sizeof(PAGE_DIR) - 1]) { kind = FD_TEXT; return 2; }
    if (!strcmp(lp, "/proc/self/maps") || !strcmp(lp, "/proc/self/cmdline") || !strcmp(lp, "/proc/self/status") ||
        !strcmp(lp, "/proc/cpuinfo") || !strcmp(lp, "/sys/devices/system/cpu/online") ||
        !strcmp(lp, "/sys/devices/system/cpu/possible")) { kind = FD_TEXT; return 2; }
    if (ProcNode n = procNode(lp)) { kind = n == PN_DIR ? FD_PROCDIR : FD_TEXT; return 2; }
    return 0;
}

char* virtualText(Proc* p, const char* lp, u64& len) {
    if (!strncmp(lp, PAGE_DIR, sizeof(PAGE_DIR) - 1)) return desk::browserPage(lp + sizeof(PAGE_DIR) - 1, len);
    bool own = !strcmp(lp, "/proc/self/maps") || !strcmp(lp, "/proc/self/cmdline") || !strcmp(lp, "/proc/cpuinfo");
    if (!own && !strncmp(lp, "/proc", 5)) return procText(lp, len);
    constexpr u64 CAP = 64 * 1024;
    char* b = static_cast<char*>(heap::kmalloc(CAP));
    if (!b) return nullptr;
    u64 n = 0;
    auto add = [&](const char* s) { for (; *s && n < CAP - 1; ++s) b[n++] = *s; };
    auto hex = [&](u64 v, int w) { char t[17]; for (int i = w - 1; i >= 0; --i) { t[i] = "0123456789abcdef"[v & 15]; v >>= 4; } t[w] = 0; add(t); };
    auto dec = [&](u64 v) { char t[24]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); while (k) { char c[2] = { t[--k], 0 }; add(c); } };
    if (!strcmp(lp, "/proc/self/maps")) {
        MutexGuard g(p->mm->lk);
        for (int i = 0; i < p->mm->nvma; ++i) {
            const Vma& v = p->mm->vma[i];
            hex(v.start, 12); add("-"); hex(v.end, 12); add(" ");
            add(v.prot & PR_READ ? "r" : "-"); add(v.prot & PR_WRITE ? "w" : "-"); add(v.prot & PR_EXEC ? "x" : "-");
            add("p 00000000 00:00 0");
            if (v.kind == VK_STACK) add("                          [stack]");
            else if (v.kind == VK_HEAP) add("                          [heap]");
            else if (v.kind == VK_IMAGE) { add("                          "); add(p->exe); }
            add("\n");
        }
    } else if (!strcmp(lp, "/proc/self/cmdline")) {
        add(p->exe); b[n++] = 0;
    } else if (!strcmp(lp, "/proc/cpuinfo")) {
        for (int c = 0; c < lxCpuCount(); ++c) {
            add("processor\t: "); dec((u64)c);
            add("\nvendor_id\t: GenuineIntel\nmodel name\t: x86-64\nflags\t\t: fpu sse sse2\n\n");
        }
    } else {
        // cpu/online и possible: ядра программ Linux (первое отдано рабочему столу).
        add("0");
        if (lxCpuCount() > 1) { add("-"); dec((u64)lxCpuCount() - 1); }
        add("\n");
    }
    len = n;
    return b;
}

// При включённом VPN (кроме самого sing-box) - публичные DNS по TCP: TCP к внешним
// адресам уходит в VPN, и провайдер не видит и не подменяет, какой сайт спросили.
char* resolvText(Proc* p, u64& len) {
    char* b = static_cast<char*>(heap::kmalloc(160));
    if (!b) return nullptr;
    int n = 0;
    auto put = [&](const char* s) { while (*s && n < 159) b[n++] = *s++; };
    if (net::tcpRedirectPort() && !(p && p->vpnDirect)) {
        put("nameserver 1.1.1.1\nnameserver 8.8.8.8\noptions use-vc\n");
    } else {
        net::Netif* nif = net::primary();
        u32 dns = nif && nif->dns ? nif->dns : 0x08080808;
        char ip[20];
        net::ipStr(dns, ip);
        put("nameserver "); put(ip); put("\n");
    }
    len = (u64)n;
    return b;
}

i64 pathArg(Proc* p, int dirfd, u64 upath, char* lp) {
    char up[PATH_CAP];
    if (strIn(p, up, upath, sizeof(up)) < 0) return -E_FAULT;
    if (!up[0]) return -E_NOENT;
    return linuxPathOf(p, dirfd, up, lp);
}

i64 truncateNode(fs::Node* n, u64 size) {
    if (!fs::resize(n, size)) return -E_IO;
    fileCacheResize(n);
    return 0;
}

// Номер дескриптора из /proc/self/fd/N или /dev/fd/N, -1 - путь не такой.
int fdOfPath(const char* lp) {
    const char* s = !strncmp(lp, "/proc/self/fd/", 14) ? lp + 14 : !strncmp(lp, "/dev/fd/", 8) ? lp + 8 : nullptr;
    if (!s || *s < '0' || *s > '9') return -1;
    int fd = 0;
    for (; *s >= '0' && *s <= '9' && fd < MAX_FD; ++s) fd = fd * 10 + (*s - '0');
    return *s ? -1 : fd;
}

// Открыть заново через /proc/self/fd/N. Firefox так получает из общей памяти второй
// дескриптор, только для чтения: у него свои флаги и своё смещение, память та же.
// Каналы, сокеты и терминал отдаём тем же описанием, как dup.
i64 reopenFd(Proc* p, int old, int flags) {
    FdHold hold(p, old);
    Fd* f = hold.f;
    if (!f) return -E_NOENT;
    bool own = f->kind == FD_MEMFD || f->kind == FD_FILE || f->kind == FD_DIR;
    Fd* n = f;
    if (own) {
        if ((flags & O_DIRECTORY) && f->kind != FD_DIR) return -E_NOTDIR;
        if (f->kind == FD_DIR && (flags & O_ACCMODE)) return -E_ISDIR;
        n = fdNew(f->kind);
        if (!n) return -E_NOMEM;
        n->node = f->node;
        n->shm = f->shm;
        shmRef(n->shm);
        n->flags = flags & ~O_CLOEXEC;
        scopy(n->path, f->path, PATH_CAP);
        if ((flags & O_TRUNC) && (flags & O_ACCMODE)) {
            if (n->kind == FD_MEMFD) shmResize(n->shm, 0);
            else truncateNode(static_cast<fs::Node*>(n->node), 0);
        }
    } else fdRef(f);
    int fd = fdInstall(p, n, (flags & O_CLOEXEC) != 0);
    if (fd < 0) fdPut(n);
    return fd;
}

i64 openPath(Proc* p, int dirfd, u64 upath, int flags) {
    char lp[PATH_CAP];
    i64 r = pathArg(p, dirfd, upath, lp);
    if (r) return r;
    int again = fdOfPath(lp);
    if (again >= 0) return reopenFd(p, again, flags);
    u8 vk;
    int v = virtualKind(lp, vk);
    Fd* f = nullptr;
    if (!strcmp(lp, "/dev/yvak/window") || !strcmp(lp, "/dev/yvak/audio") || !strcmp(lp, "/dev/yvak/mic")) {
        bool isMic = lp[10] == 'm';
        f = lp[10] == 'w' ? windowOpen(p) : isMic ? micOpen() : audioOpen();
        if (f) f->flags = flags;
        if (!f) return isMic ? -19 : -E_MFILE;          // ENODEV: микрофона нет
        scopy(f->path, lp, PATH_CAP);
        int fd = fdInstall(p, f, (flags & O_CLOEXEC) != 0);
        if (fd < 0) fdPut(f);
        return fd;
    }
    if (v) {
        if ((flags & O_DIRECTORY) && vk != FD_PROCDIR) return -E_NOTDIR;
        f = fdNew(vk);
        if (!f) return -E_NOMEM;
        if (v == 2) { f->text = virtualText(p, lp, f->textLen); if (!f->text) { fdPut(f); return -E_NOMEM; } }
        if (vk == FD_TTY_OUT || vk == FD_TTY_IN) { f->tty = p->tty; if (f->tty) __atomic_add_fetch(&f->tty->refs, 1, __ATOMIC_ACQ_REL); }
    } else {
        char real[PATH_CAP];
        fs::Node* n = static_cast<fs::Node*>(lookupLinux(p, lp, !(flags & O_NOFOLLOW), real));
        if (!n && !strcmp(lp, "/etc/resolv.conf")) {
            // Своего resolv.conf в корне нет: DNS из настроек сети ЫвакОС.
            f = fdNew(FD_TEXT);
            if (!f) return -E_NOMEM;
            f->text = resolvText(p, f->textLen);
            if (!f->text) { fdPut(f); return -E_NOMEM; }
            f->flags = 0;
            scopy(f->path, lp, PATH_CAP);
            int fd = fdInstall(p, f, (flags & O_CLOEXEC) != 0);
            if (fd < 0) fdPut(f);
            return fd;
        }
        if (n && (flags & O_CREAT) && (flags & O_EXCL)) return -E_EXIST;
        if (!n && (flags & O_CREAT)) {
            const char* name;
            fs::Node* d = static_cast<fs::Node*>(parentOf(p, lp, name));
            if (!d) return -E_NOENT;
            n = fs::createFile(d, name);
            if (!n) return -E_ACCES;
            scopy(real, lp, PATH_CAP);
        }
        if (!n) return -E_NOENT;
        if ((flags & O_DIRECTORY) && !n->isDir) return -E_NOTDIR;
        if (n->isDir && (flags & O_ACCMODE) != 0) return -E_ISDIR;
        if (!n->isDir && (flags & O_TRUNC) && (flags & O_ACCMODE) != 0 && fs::sizeOf(n)) truncateNode(n, 0);
        f = fdNew(n->isDir ? FD_DIR : FD_FILE);
        if (!f) return -E_NOMEM;
        f->node = n;
        if (n->isDir) fs::list(n);
        scopy(lp, real, PATH_CAP);
    }
    f->flags = flags & ~O_CLOEXEC;
    scopy(f->path, lp, PATH_CAP);
    int fd = fdInstall(p, f, (flags & O_CLOEXEC) != 0);
    if (fd < 0) fdPut(f);
    return fd;
}

void fillStat(const Meta& m, u8* st) {
    memset(st, 0, 144);
    u64 dev = 1, nlink = m.mode & 0040000 ? 2 : 1, blk = 4096, blocks = (m.size + 511) / 512;
    memcpy(st + 0, &dev, 8); memcpy(st + 8, &m.ino, 8); memcpy(st + 16, &nlink, 8);
    memcpy(st + 24, &m.mode, 4); memcpy(st + 40, &m.rdev, 8); memcpy(st + 48, &m.size, 8);
    memcpy(st + 56, &blk, 8); memcpy(st + 64, &blocks, 8);
    memcpy(st + 72, &m.mtime, 8); memcpy(st + 88, &m.mtime, 8); memcpy(st + 104, &m.mtime, 8);
}

void fillStatx(const Meta& m, u8* sx) {
    memset(sx, 0, 256);
    u32 mask = 0x7FF, blk = 4096, nlink = m.mode & 0040000 ? 2 : 1;
    u16 mode = (u16)m.mode;
    u64 blocks = (m.size + 511) / 512;
    memcpy(sx + 0, &mask, 4); memcpy(sx + 4, &blk, 4); memcpy(sx + 16, &nlink, 4);
    memcpy(sx + 28, &mode, 2); memcpy(sx + 32, &m.ino, 8); memcpy(sx + 40, &m.size, 8); memcpy(sx + 48, &blocks, 8);
    for (int off = 64; off <= 112; off += 16) memcpy(sx + off, &m.mtime, 8);
    u32 major = (u32)(m.rdev >> 8), minor = (u32)(m.rdev & 0xFF), one = 1;
    memcpy(sx + 128, &major, 4); memcpy(sx + 132, &minor, 4); memcpy(sx + 140, &one, 4);
}

bool metaFd(Fd* f, int fd, Meta& m) {
    if (!f) return false;
    if (f->kind == FD_FILE || f->kind == FD_DIR) return metaNode(static_cast<fs::Node*>(f->node), m, false);
    m.mode = f->kind == FD_PROCDIR ? 0040555 : f->kind == FD_TEXT || f->kind == FD_MEMFD ? 0100644 : f->kind == FD_PIPE_R || f->kind == FD_PIPE_W ? 0010600 :
             f->kind == FD_SOCK ? 0140777 : 0020666;
    m.size = f->kind == FD_TEXT ? f->textLen : f->kind == FD_MEMFD ? shmSize(f->shm) : 0;
    bool tty = f->kind == FD_TTY_IN || f->kind == FD_TTY_OUT;
    // glibc ttyname() сверяет ino, dev и rdev дескриптора с stat("/dev/pts/0").
    m.ino = tty ? TTY_INO : 1000 + (u64)fd;
    if (tty) m.mode = 0020620;
    m.mtime = 0;
    m.rdev = f->kind == FD_NULL ? 0x103 : f->kind == FD_ZERO ? 0x105 : f->kind == FD_RANDOM ? 0x109 : tty ? TTY_RDEV : 0;
    return true;
}

// stat по пути или по дескриптору (пустой путь с AT_EMPTY_PATH); out - stat или statx.
i64 statCommon(Proc* p, int dirfd, u64 upath, int flags, u64 out, bool x) {
    Meta m;
    char up[PATH_CAP];
    if (upath) { if (strIn(p, up, upath, sizeof(up)) < 0) return -E_FAULT; }
    else up[0] = 0;
    if (!up[0]) {
        if (upath && !(flags & AT_EMPTY_PATH)) return -E_NOENT;
        FdHold dirHold(p, dirfd);
        if (!metaFd(dirHold.f, dirfd, m)) return -E_BADF;
    } else {
        char lp[PATH_CAP];
        int r = linuxPathOf(p, dirfd, up, lp);
        if (r) return r;
        u8 vk;
        bool nofollow = (flags & AT_SYMLINK_NOFOLLOW) != 0;
        if (virtualKind(lp, vk)) {
            bool tty = vk == FD_TTY_IN || vk == FD_TTY_OUT;
            m.mode = vk == FD_PROCDIR ? 0040555 : vk == FD_TEXT ? 0100444 : tty ? 0020620 : 0020666;
            m.size = 0; m.ino = tty ? TTY_INO : 7; m.mtime = 0; m.rdev = tty ? TTY_RDEV : vk == FD_TEXT || vk == FD_PROCDIR ? 0 : 0x103;
        } else if (fdOfPath(lp) >= 0) {
            FdHold hold(p, fdOfPath(lp));
            if (!hold.f || !metaFd(hold.f, fdOfPath(lp), m)) return -E_NOENT;
            if (nofollow) { m.mode = 0120777; m.size = 64; }
        } else if (!strcmp(lp, "/proc/self/exe")) {
            if (!metaNode(static_cast<fs::Node*>(lookupLinux(p, p->exe, true)), m, false)) return -E_NOENT;
        } else if (!strcmp(lp, "/proc/self/fd") || !strcmp(lp, "/proc/self") || !strcmp(lp, "/proc")) {
            m.mode = 0040555; m.size = 0; m.ino = 9; m.mtime = 0; m.rdev = 0;
        } else if (!metaNode(static_cast<fs::Node*>(lookupLinux(p, lp, !nofollow)), m, nofollow)) return -E_NOENT;
    }
    u8 buf[256];
    if (x) fillStatx(m, buf); else fillStat(m, buf);
    return copyOut(p, out, buf, x ? 256 : 144) ? 0 : -E_FAULT;
}

// Папка /proc: записи "вид, имя" уже собраны при открытии, off - место в тексте.
i64 getProcDents(Proc* p, Fd* f, u64 buf, u64 cap) {
    u8 tmp[4096];
    u64 limit = cap < sizeof(tmp) ? cap : sizeof(tmp), n = 0;
    while (f->off < f->textLen) {
        const char* e = f->text + f->off;
        u64 nl = strlen(e + 1), rec = (19 + nl + 1 + 7) & ~7ull, ino = 1000000 + f->off;
        if (n + rec > limit) { if (!n) return -E_INVAL; break; }
        i64 next = (i64)(f->off + nl + 2);
        u16 rl = (u16)rec;
        memset(tmp + n, 0, rec);
        memcpy(tmp + n, &ino, 8); memcpy(tmp + n + 8, &next, 8); memcpy(tmp + n + 16, &rl, 2);
        tmp[n + 18] = (u8)e[0]; memcpy(tmp + n + 19, e + 1, nl);
        n += rec;
        f->off = (u64)next;
    }
    return copyOut(p, buf, tmp, n) ? (i64)n : -E_FAULT;
}

i64 getdents(Proc* p, int fd, u64 buf, u64 cap) {
    FdHold fHold(p, fd);
    Fd* f = fHold.f;
    if (!f) return -E_BADF;
    if (f->kind == FD_PROCDIR) return getProcDents(p, f, buf, cap);
    if (f->kind != FD_DIR) return -E_NOTDIR;
    fs::Node* d = static_cast<fs::Node*>(f->node);
    u8 tmp[4096];
    u64 limit = cap < sizeof(tmp) ? cap : sizeof(tmp), n = 0;
    // Записи собираем под замком ФС в буфер ядра, в память программы - уже без него:
    // запись туда может подкачивать страницы под замком памяти процесса, а другой поток
    // этого процесса под тем же замком памяти ждёт ФС (так висел весь рабочий стол).
    bool more = false;
    {
    MutexGuard g(fs::treeLock());
    // 0 - ".", 1 - "..", дальше дети по порядку.
    // Папка из нескольких слоёв (программа поверх корня): сначала дети главного узла,
    // потом то, чего в нём нет.
    void* dirs[linuxpack::MAX_LAYERS + 1] = { d };
    int nd = mergedDirs(p, f->path, dirs, linuxpack::MAX_LAYERS + 1);
    if (nd < 1 || dirs[nd - 1] != d) { nd = 1; dirs[0] = d; }
    int at = nd - 1;
    auto dirAt = [&dirs](int i) { return static_cast<fs::Node*>(dirs[i]); };
    auto settle = [&](fs::Node* k) {                  // пропустить повторы и пустые слои
        for (;;) {
            if (!k) { if (at <= 0) return k; k = dirAt(--at)->firstChild; continue; }
            bool seen = false;
            for (int i = at + 1; i < nd && !seen; ++i) seen = fs::find(dirAt(i), k->name) != nullptr;
            if (!seen) return k;
            k = k->nextSibling;
        }
    };
    fs::Node* c = settle(d->firstChild);
    for (u64 skip = f->off > 2 ? f->off - 2 : 0; c && skip; --skip) c = settle(c->nextSibling);
    for (;;) {
        const char* name; u8 type; u64 ino;
        char t[PATH_CAP];
        if (f->off == 0) { name = "."; type = 4; ino = inoOf(d); }
        else if (f->off == 1) { name = ".."; type = 4; ino = inoOf(d->parent ? d->parent : d); }
        else if (c) { name = c->name; type = c->isDir ? 4 : linkTarget(c, t, PATH_CAP) >= 0 ? 10 : 8; ino = inoOf(c); }
        else break;
        u64 nl = strlen(name), rec = (19 + nl + 1 + 7) & ~7ull;
        if (n + rec > limit) break;
        i64 next = (i64)f->off + 1;
        u16 rl = (u16)rec;
        memset(tmp + n, 0, rec);
        memcpy(tmp + n, &ino, 8); memcpy(tmp + n + 8, &next, 8); memcpy(tmp + n + 16, &rl, 2);
        tmp[n + 18] = type; memcpy(tmp + n + 19, name, nl);
        n += rec;
        if (f->off >= 2 && c) c = settle(c->nextSibling);
        ++f->off;
    }
    more = c || f->off < 2;
    }
    if (!n && more) return -E_INVAL;                  // буфер меньше одной записи
    return copyOut(p, buf, tmp, n) ? (i64)n : -E_FAULT;
}

i64 doMkdir(Proc* p, int dirfd, u64 upath) {
    char lp[PATH_CAP];
    i64 r = pathArg(p, dirfd, upath, lp);
    if (r) return r;
    if (lookupLinux(p, lp, false)) return -E_EXIST;
    const char* name;
    fs::Node* d = static_cast<fs::Node*>(parentOf(p, lp, name));
    if (!d) return -E_NOENT;
    return fs::mkdir(d, name) ? 0 : -E_ACCES;
}

// Файл удаляют, а он у кого-то открыт. В Unix он живёт до последнего закрытия (так работают
// временные файлы баз), а у нас узел исчезает сразу, и описатель смотрел в чужую память.
// Поэтому содержимое переезжает в безымянный объект памяти, и описатели переходят на него.
void detachOpen(fs::Node* n) {
    struct Ctx { fs::Node* n; Shm* shm; bool failed; } c{ n, nullptr, false };
    forEachProc([](Proc* q, void* v) {
        Ctx& c = *static_cast<Ctx*>(v);
        if (!q->fds || c.failed) return;
        Fd* open[16];
        for (;;) {
            int k = 0;
            {
                Guard g(q->fds->lk);
                for (Fd* f : q->fds->f) if (f && f->kind == FD_FILE && f->node == c.n && k < 16) { fdRef(f); open[k++] = f; }
            }
            if (!k) return;
            if (!c.shm) {
                u64 size = fs::sizeOf(c.n);
                c.shm = shmNew(size);
                if (!c.shm || !shmFill(c.shm, c.n, size)) c.failed = true;
            }
            for (int i = 0; i < k; ++i) {
                if (!c.failed && __atomic_exchange_n(&open[i]->kind, (u8)FD_NONE, __ATOMIC_ACQ_REL) == FD_FILE) {
                    shmRef(c.shm);
                    open[i]->shm = c.shm;
                    __atomic_store_n(&open[i]->kind, (u8)FD_MEMFD, __ATOMIC_RELEASE);
                }
                fdPut(open[i]);
            }
            if (c.failed) return;
        }
    }, &c);
    if (c.shm) shmPut(c.shm);
}

i64 doUnlink(Proc* p, int dirfd, u64 upath, int flags) {
    char lp[PATH_CAP];
    i64 r = pathArg(p, dirfd, upath, lp);
    if (r) return r;
    fs::Node* n = static_cast<fs::Node*>(lookupLinux(p, lp, false));
    if (!n) return -E_NOENT;
    if (n->isDir && !(flags & AT_REMOVEDIR)) return -E_ISDIR;
    if (!n->isDir && (flags & AT_REMOVEDIR)) return -E_NOTDIR;
    if (n->isDir && n->firstChild) return -39;   // ENOTEMPTY
    if (!n->isDir) detachOpen(n);
    fileCacheDrop(n);
    return fs::remove(n) ? 0 : -E_ACCES;
}

i64 doRename(Proc* p, int ofd, u64 opath, int nfd, u64 npath) {
    char a[PATH_CAP], b[PATH_CAP];
    i64 r = pathArg(p, ofd, opath, a);
    if (r) return r;
    r = pathArg(p, nfd, npath, b);
    if (r) return r;
    fs::Node* n = static_cast<fs::Node*>(lookupLinux(p, a, false));
    if (!n) return -E_NOENT;
    if (fs::Node* old = static_cast<fs::Node*>(lookupLinux(p, b, false))) { if (old == n) return 0; if (!old->isDir) { fs::keepVersion(old); detachOpen(old); } fileCacheDrop(old); fs::remove(old); }
    const char* name;
    fs::Node* d = static_cast<fs::Node*>(parentOf(p, b, name));
    if (!d) return -E_NOENT;
    if (n->parent != d && !fs::move(n, d)) return -E_ACCES;
    if (strcmp(n->name, name) && !fs::rename(n, name)) return -E_ACCES;
    return 0;
}

// Жёстких ссылок наши ФС не знают: link делает копию. Тем, кто так копит неизменяемые
// файлы (кэш WebKit складывает тела ответов в blob и ссылается на них), этого хватает.
// Без link кэш WebKit не дописывал записи, и страница ждала их минуту.
i64 doLink(Proc* p, int ofd, u64 opath, int nfd, u64 npath, int flags) {
    constexpr int AT_SYMLINK_FOLLOW = 0x400;
    constexpr u64 CHUNK = 64 * 1024;
    char a[PATH_CAP], b[PATH_CAP];
    i64 r = pathArg(p, ofd, opath, a);
    if (r) return r;
    r = pathArg(p, nfd, npath, b);
    if (r) return r;
    fs::Node* src = static_cast<fs::Node*>(lookupLinux(p, a, (flags & AT_SYMLINK_FOLLOW) != 0));
    if (!src) return -E_NOENT;
    if (src->isDir) return -E_PERM;
    if (lookupLinux(p, b, false)) return -E_EXIST;
    const char* name;
    fs::Node* d = static_cast<fs::Node*>(parentOf(p, b, name));
    if (!d) return -E_NOENT;
    fs::Node* n = fs::createFile(d, name);
    if (!n) return -E_ACCES;
    u64 size = fs::sizeOf(src);
    if (!size) return fs::write(n, "", 0, false) ? 0 : -E_IO;
    char* buf = static_cast<char*>(heap::kmalloc(CHUNK));
    if (!buf) { fs::remove(n); return -E_NOMEM; }
    for (u64 off = 0; off < size;) {
        u64 want = size - off < CHUNK ? size - off : CHUNK;
        i64 got = fs::readAt(src, off, buf, want);
        if (got <= 0 || !fs::write(n, buf, (u64)got, off != 0)) { heap::kfree(buf); fs::remove(n); return -E_IO; }
        off += (u64)got;
    }
    heap::kfree(buf);
    fileCacheDrop(n);
    return 0;
}

i64 doSymlink(Proc* p, u64 utarget, int dirfd, u64 upath) {
    char target[PATH_CAP], lp[PATH_CAP];
    if (strIn(p, target, utarget, PATH_CAP) < 0) return -E_FAULT;
    i64 r = pathArg(p, dirfd, upath, lp);
    if (r) return r;
    if (lookupLinux(p, lp, false)) return -E_EXIST;
    const char* name;
    fs::Node* d = static_cast<fs::Node*>(parentOf(p, lp, name));
    if (!d) return -E_NOENT;
    fs::Node* n = fs::createFile(d, name);
    if (!n) return -E_ACCES;
    char buf[PATH_CAP + LINK_MAGIC_LEN];
    memcpy(buf, LINK_MAGIC, LINK_MAGIC_LEN);
    u64 tl = strlen(target);
    memcpy(buf + LINK_MAGIC_LEN, target, tl);
    return fs::write(n, buf, LINK_MAGIC_LEN + tl, false) ? 0 : -E_IO;
}

i64 readlink(Proc* p, int dirfd, u64 upath, u64 buf, u64 cap) {
    char lp[PATH_CAP];
    i64 r = pathArg(p, dirfd, upath, lp);
    if (r) return r;
    char t[PATH_CAP];
    const char* target = nullptr;
    if (!strcmp(lp, "/proc/self/exe")) target = p->exe;
    else if (!strcmp(lp, "/proc/self")) { int k = 0; char d[12]; for (int v = p->pid; v; v /= 10) d[k++] = (char)('0' + v % 10); int o = 0; while (k) t[o++] = d[--k]; t[o] = 0; target = t; }
    else if (!strncmp(lp, "/proc/self/fd/", 14)) {
        int fd = 0; for (const char* s = lp + 14; *s >= '0' && *s <= '9'; ++s) fd = fd * 10 + (*s - '0');
        FdHold fHold(p, fd);
        Fd* f = fHold.f;
        if (!f) return -E_NOENT;
        target = f->path[0] ? f->path : f->kind == FD_PIPE_R || f->kind == FD_PIPE_W ? "pipe:[1]"
               : f->tty && f->tty->pty ? "/dev/pts/0" : "/dev/tty";
    } else {
        void* n = lookupLinux(p, lp, false);
        if (!n) return -E_NOENT;
        if (linkTarget(n, t, PATH_CAP) < 0) return -E_INVAL;
        target = t;
    }
    u64 n = strlen(target);
    if (n > cap) n = cap;
    return copyOut(p, buf, target, n) ? (i64)n : -E_FAULT;
}

i64 dupTo(Proc* p, int fd, int to, bool cloexec) {
    FdHold fHold(p, fd);
    Fd* f = fHold.f;
    if (!f || to < 0 || to >= MAX_FD) return -E_BADF;
    if (to == fd) return to;
    FdTable* t = p->fds;
    fdRef(f);
    Fd* old;
    {
        Guard g(t->lk);
        old = t->f[to];
        t->f[to] = f;
        t->cloexec[to] = cloexec;
    }
    if (old) fdPut(old);
    return to;
}

i64 closeFd(Proc* p, int fd) {
    if (fd < 0 || fd >= MAX_FD) return -E_BADF;
    Fd* f;
    {
        Guard g(p->fds->lk);
        f = p->fds->f[fd];
        p->fds->f[fd] = nullptr;
        p->fds->cloexec[fd] = false;
    }
    if (!f) return -E_BADF;
    fdPut(f);
    return 0;
}

// Чтение или запись кусками через буфер ядра; pos >= 0 - pread/pwrite (смещение не трогаем).
i64 rwChunked(Proc* p, int fd, u64 ubuf, u64 len, bool write, i64 pos) {
    FdHold fHold(p, fd);
    Fd* f = fHold.f;
    if (!f) return -E_BADF;
    fdRef(f);
    // pread и pwrite работают со своей копией описателя: раньше они на время меняли общую
    // позицию, и два потока на одном файле читали не то место.
    Fd own;
    if (pos >= 0) { memcpy(static_cast<void*>(&own), f, sizeof(own)); own.off = (u64)pos; }
    Fd* io = pos >= 0 ? &own : f;
    u64 chunk = len < IO_CHUNK ? len : IO_CHUNK;
    char* tmp = static_cast<char*>(heap::kmalloc(chunk ? chunk : 1));
    i64 r = 0;
    u64 total = 0;
    if (!tmp) r = -E_NOMEM;
    while (tmp && total < len) {
        u64 k = len - total < chunk ? len - total : chunk;
        if (write) {
            if (!copyIn(p, tmp, ubuf + total, k)) { r = -E_FAULT; break; }
            r = fdWrite(p, io, tmp, k);
        } else {
            r = fdRead(p, io, tmp, k);
            if (r > 0 && !copyOut(p, ubuf + total, tmp, (u64)r)) r = -E_FAULT;
        }
        if (r <= 0) break;
        total += (u64)r;
        // Обычный файл читается целиком: программы не проверяют, что пришло меньше (так
        // Audacity теряла перевод). Канал и терминал отдают то, что есть, и не ждут.
        bool whole = write || f->kind == FD_FILE || f->kind == FD_MEMFD || f->kind == FD_TEXT;
        if ((u64)r < k || !whole) break;
    }
    if (tmp) heap::kfree(tmp);
    fdPut(f);
    return total ? (i64)total : r;
}
}  // namespace

// ---- таблица дескрипторов ----
Fd* fdNew(u8 kind) {
    void* m = heap::kmalloc(sizeof(Fd));
    if (!m) return nullptr;
    Fd* f = new (m) Fd();
    f->kind = kind;
    return f;
}
void fdRef(Fd* f) { __atomic_add_fetch(&f->refs, 1, __ATOMIC_ACQ_REL); }
void fdPut(Fd* f) {
    if (!f || __atomic_sub_fetch(&f->refs, 1, __ATOMIC_ACQ_REL) > 0) return;
    if (f->kind == FD_PIPE_R || f->kind == FD_PIPE_W) pipeClose(f);
    if (f->kind == FD_SOCK || f->kind == FD_EPOLL || f->kind == FD_TIMER) objClose(f);
    if (f->kind == FD_WINDOW) windowClose(f);
    if (f->kind == FD_AUDIO) audioClose(f);
    if (f->kind == FD_MIC) micClose(f);
    if (f->kind == FD_FILE && (f->flags & O_ACCMODE) != 0) fs::flushSoon(static_cast<fs::Node*>(f->node));
    if (f->shm) shmPut(f->shm);
    if (f->tty && __atomic_sub_fetch(&f->tty->refs, 1, __ATOMIC_ACQ_REL) == 0) heap::kfree(f->tty);
    if (f->text) heap::kfree(f->text);
    heap::kfree(f);
}

Fd* fdGet(Proc* p, int fd) {
    if (!p->fds || fd < 0 || fd >= MAX_FD) return nullptr;
    return __atomic_load_n(&p->fds->f[fd], __ATOMIC_ACQUIRE);
}

Fd* fdAcquire(Proc* p, int fd) {
    if (!p->fds || fd < 0 || fd >= MAX_FD) return nullptr;
    Guard g(p->fds->lk);
    Fd* f = p->fds->f[fd];
    if (f) fdRef(f);
    return f;
}

FdHold::~FdHold() { if (f) fdPut(f); }

int fdInstall(Proc* p, Fd* f, bool cloexec, int from) {
    FdTable* t = p->fds;
    Guard g(t->lk);
    for (int i = from < 0 ? 0 : from; i < MAX_FD; ++i)
        if (!t->f[i]) { t->f[i] = f; t->cloexec[i] = cloexec; return i; }
    return -E_MFILE;
}

FdTable* fdsNew() {
    void* m = heap::kmalloc(sizeof(FdTable));
    return m ? new (m) FdTable() : nullptr;
}

FdTable* fdsClone(FdTable* src) {
    FdTable* t = fdsNew();
    if (!t) return nullptr;
    Guard g(src->lk);
    for (int i = 0; i < MAX_FD; ++i)
        if (src->f[i]) { t->f[i] = src->f[i]; fdRef(t->f[i]); t->cloexec[i] = src->cloexec[i]; }
    return t;
}

void fdsPut(FdTable* t) {
    if (!t || __atomic_sub_fetch(&t->refs, 1, __ATOMIC_ACQ_REL) > 0) return;
    for (Fd* f : t->f) if (f) fdPut(f);
    heap::kfree(t);
}

void closeOnExec(FdTable* t) {
    for (int i = 0; i < MAX_FD; ++i) {
        Fd* f = nullptr;
        {
            Guard g(t->lk);
            if (t->f[i] && t->cloexec[i]) { f = t->f[i]; t->f[i] = nullptr; t->cloexec[i] = false; }
        }
        if (f) fdPut(f);
    }
}

bool g_ttyToLog = false;

void ttyOut(Tty* t, const char* s, u64 n) {
    if (!t) return;
    if (g_ttyToLog) {
        char line[256];
        u64 k = n < sizeof(line) - 1 ? n : sizeof(line) - 1;
        memcpy(line, s, k); line[k] = 0;
        klog::f("lx> %s%s", line, k && line[k - 1] == '\n' ? "" : "\n");
    }
    Guard g(t->lk);
    for (u64 i = 0; i < n; ++i) {
        if (t->outLen == OUT_CAP) { t->outHead = (t->outHead + 1) % OUT_CAP; --t->outLen; }   // старое уходит
        t->out[(t->outHead + t->outLen) % OUT_CAP] = s[i];
        ++t->outLen;
    }
}

namespace {
// Положить байты в вывод терминала; столько, сколько влезло.
u64 outPush(Tty* y, const char* s, u64 n) {
    u64 k = 0;
    while (k < n && y->outLen < OUT_CAP) {
        y->out[(y->outHead + y->outLen) % OUT_CAP] = s[k++];
        ++y->outLen;
    }
    return k;
}
}

i64 ttyWrite(Task* t, Tty* y, const char* s, u64 n) {
    if (!y) return (i64)n;
    if (!y->pty && !y->lossless) { ttyOut(y, s, n); return (i64)n; }
    // Псевдотерминал: \n в \r\n по termios, а когда окно не успевает - ждём, а не теряем.
    u64 done = 0;
    int spins = 0;
    while (done < n) {
        char tmp[512];
        u64 take = n - done < sizeof(tmp) / 2 ? n - done : sizeof(tmp) / 2;
        u64 used = 0;
        {
            Guard g(y->lk);
            if (!y->pty) used = outPush(y, s + done, n - done);
            else if ((u64)(OUT_CAP - y->outLen) >= take * 2) {
                Out o{tmp, (int)sizeof(tmp)};
                outputProcess(y->tio, s + done, (int)take, o);
                outPush(y, tmp, (u64)o.len);
                used = take;
            }
        }
        if (used) { done += used; spins = 0; continue; }
        if (!t || waitTick(t, spins)) return done ? (i64)done : -E_INTR;
    }
    return (i64)n;
}

void ttySignalGroup(Tty* y, int pgid, int sig) {
    struct Ctx { Tty* y; int pgid; int sig; } c{ y, pgid, sig };
    forEachProc([](Proc* q, void* v) {
        Ctx* c = static_cast<Ctx*>(v);
        if (q->state == PS_LIVE && q->tty == c->y && (!c->pgid || q->pgid == c->pgid)) sendSignal(q, nullptr, c->sig);
    }, &c);
}

i64 ttyIoctl(Proc* p, Tty* y, u64 req, u64 arg) {
    enum : u64 {
        TCGETS = 0x5401, TCSETS = 0x5402, TCSETSW = 0x5403, TCSETSF = 0x5404, TCSBRK = 0x5409, TCXONC = 0x540A,
        TCFLSH = 0x540B, TIOCSCTTY = 0x540E, TIOCGPGRP = 0x540F, TIOCSPGRP = 0x5410, TIOCOUTQ = 0x5411,
        TIOCGWINSZ = 0x5413, TIOCSWINSZ = 0x5414, FIONREAD = 0x541B, TIOCNOTTY = 0x5422, TIOCGSID = 0x5429,
    };
    constexpr int SIGWINCH = 28;
    if (!y) return -E_NOTTY;
    switch (req) {
        case TIOCGWINSZ: {
            u16 ws[4] = { y->rows, y->cols, 0, 0 };
            return copyOut(p, arg, ws, 8) ? 0 : -E_FAULT;
        }
        case FIONREAD: { int v; { Guard g(y->lk); v = y->inLen; } return copyOut(p, arg, &v, 4) ? 0 : -E_FAULT; }
        case TIOCOUTQ: { int v = 0; return copyOut(p, arg, &v, 4) ? 0 : -E_FAULT; }
        default: break;
    }
    // Дальше - только настоящий терминал. Окно терминала ЫвакОС пока построчное: там
    // честно говорим "не терминал", иначе программы начнут рисовать то, чего оно не умеет.
    if (!y->pty) return -E_NOTTY;
    switch (req) {
        case TCGETS: { Termios t; { Guard g(y->lk); t = y->tio; } return copyOut(p, arg, &t, sizeof(t)) ? 0 : -E_FAULT; }
        case TCSETS: case TCSETSW: case TCSETSF: {
            Termios t;
            if (!copyIn(p, &t, arg, sizeof(t))) return -E_FAULT;
            Guard g(y->lk);
            if (req == TCSETSF) { y->inLen = 0; y->edit.len = 0; }
            // Из построчного в сырой: недонабранная строка уходит программе.
            if ((y->tio.lflag & tio::ICANON) && !(t.lflag & tio::ICANON)) {
                for (int i = 0; i < y->edit.len && y->inLen < Tty::IN_CAP; ++i) {
                    y->in[(y->inHead + y->inLen) % Tty::IN_CAP] = y->edit.buf[i];
                    ++y->inLen;
                }
                y->edit.len = 0;
            }
            y->tio = t;
            return 0;
        }
        case TIOCSWINSZ: {
            u16 ws[4];
            if (!copyIn(p, ws, arg, 8)) return -E_FAULT;
            { Guard g(y->lk); y->rows = ws[0]; y->cols = ws[1]; }
            ttySignalGroup(y, y->fgPgid, SIGWINCH);
            return 0;
        }
        case TIOCGPGRP: { int v = y->fgPgid ? y->fgPgid : p->pgid; return copyOut(p, arg, &v, 4) ? 0 : -E_FAULT; }
        case TIOCSPGRP: { int v; if (!copyIn(p, &v, arg, 4)) return -E_FAULT; y->fgPgid = v; return 0; }
        case TIOCGSID: { int v = p->pgid; return copyOut(p, arg, &v, 4) ? 0 : -E_FAULT; }
        case TCFLSH: {
            Guard g(y->lk);
            if (arg == 0 || arg == 2) { y->inLen = 0; y->edit.len = 0; }
            return 0;
        }
        case TCSBRK: case TCXONC: case TIOCSCTTY: case TIOCNOTTY: return 0;
        default: return -E_NOTTY;
    }
}

i64 ttyRead(Task* t, Fd* f, char* data, u64 n) {
    Tty* y = f->tty ? f->tty : t ? t->proc->tty : nullptr;
    if (!y) return 0;
    int spins = 0;
    for (;;) {
        {
            Guard g(y->lk);
            bool lines = !y->pty || (y->tio.lflag & tio::ICANON);
            if (y->inLen) {
                u64 k = 0;
                while (k < n && y->inLen) {
                    char c = y->in[y->inHead];
                    data[k++] = c;
                    y->inHead = (y->inHead + 1) % Tty::IN_CAP;
                    --y->inLen;
                    if (c == '\n' && lines) break;           // как терминал в режиме строк
                }
                lxKick();
                return (i64)k;
            }
            if (y->inEof) { y->inEof = false; return 0; }
            if (!lines && y->tio.cc[tio::VMIN] == 0) return 0;  // сырой режим без ожидания
        }
        if (f->flags & 0x800) return -E_AGAIN;
        if (waitTick(t, spins)) return -E_INTR;
    }
}

i64 fdWrite(Proc* p, Fd* f, const char* data, u64 n) {
    switch (f->kind) {
        case FD_TTY_OUT: case FD_TTY_IN: return ttyWrite(currentTask(), f->tty ? f->tty : p->tty, data, n);
        case FD_NULL: case FD_ZERO: case FD_RANDOM: return (i64)n;
        case FD_PIPE_W: return pipeWrite(currentTask(), f, data, n);
        case FD_SOCK: return sockWrite(currentTask(), f, data, n);
        case FD_MEMFD: return shmWrite(f, data, n);
        case FD_WINDOW: return windowWrite(f, data, n);
        case FD_AUDIO: return audioWrite(currentTask(), f, data, n);
        case FD_EVENT: {
            if (n < 8) return -E_INVAL;
            u64 v; memcpy(&v, data, 8);
            if (v == ~0ull) return -E_INVAL;
            __atomic_add_fetch(&f->counter, v, __ATOMIC_ACQ_REL);
            lxKick();
            return 8;
        }
        case FD_FILE: {
            if ((f->flags & O_ACCMODE) == 0) return -E_BADF;
            fs::Node* nd = static_cast<fs::Node*>(f->node);
            u64 size = fs::sizeOf(nd);
            if (f->flags & O_APPEND) f->off = size;
            u64 at = f->off;
            if (!fs::writeAt(nd, at, data, n)) return -E_IO;
            fileCacheWrite(nd, at, data, n);  // окна mmap того же файла видят новое
            f->off += n;
            return (i64)n;
        }
        default: return -E_BADF;
    }
}

namespace {
// Файл с тома читаем через кэш страниц, общий с mmap: повторное чтение не ходит на диск.
// Огромные файлы (фильмы) идут мимо, чтобы не вытеснять из памяти программы.
i64 fileRead(Fd* f, char* data, u64 n) {
    constexpr u64 CACHE_MAX = 256ull << 20;
    fs::Node* nd = static_cast<fs::Node*>(f->node);
    if ((nd->flags & fs::NF_EXTERNAL) && !nd->data && fs::sizeOf(nd) <= CACHE_MAX) {
        if (Shm* s = fileCache(nd, f->path)) {
            i64 r = shmCopy(s, f->off, data, n);
            shmPut(s);
            if (r >= 0) return r;
        }
    }
    return fs::readAt(nd, f->off, data, n);
}
}

i64 fdRead(Proc*, Fd* f, char* data, u64 n) {
    switch (f->kind) {
        case FD_TTY_IN: return ttyRead(currentTask(), f, data, n);
        case FD_NULL: return 0;
        case FD_ZERO: memset(data, 0, n); return (i64)n;
        case FD_RANDOM: net::tls::randomBytes(data, (int)n); return (i64)n;
        case FD_PIPE_R: case FD_EVENT: return pipeRead(currentTask(), f, data, n);
        case FD_SOCK: return sockRead(currentTask(), f, data, n);
        case FD_TIMER: return timerRead(currentTask(), f, data, n);
        case FD_MEMFD: return shmRead(f, data, n);
        case FD_WINDOW: return windowRead(currentTask(), f, data, n);
        case FD_AUDIO: return audioRead(f, data, n);
        case FD_MIC: return micRead(currentTask(), f, data, n);
        case FD_TEXT: {
            if (f->off >= f->textLen) return 0;
            u64 k = f->textLen - f->off < n ? f->textLen - f->off : n;
            memcpy(data, f->text + f->off, k);
            f->off += k;
            return (i64)k;
        }
        case FD_FILE: {
            if ((f->flags & O_ACCMODE) == O_WRONLY) return -E_BADF;
            i64 r = fileRead(f, data, n);
            if (r < 0) return -E_IO;
            f->off += (u64)r;
            return r;
        }
        case FD_DIR: case FD_PROCDIR: return -E_ISDIR;
        default: return -E_BADF;
    }
}

bool fileSyscall(Proc* p, u64 nr, const u64* a, i64& ret) {
    switch (nr) {
        case 2: ret = openPath(p, AT_FDCWD, a[0], (int)a[1]); return true;                 // open
        case 257: ret = openPath(p, (int)a[0], a[1], (int)a[2]); return true;             // openat
        case 85: ret = openPath(p, AT_FDCWD, a[0], O_CREAT | O_WRONLY | O_TRUNC); return true;   // creat
        case 3: ret = closeFd(p, (int)a[0]); return true;
        case 436: {                                                                        // close_range
            constexpr u64 CLOSE_RANGE_CLOEXEC = 4;
            u64 first = a[0], last = a[1] < (u64)MAX_FD - 1 ? a[1] : (u64)MAX_FD - 1;
            if (first > a[1]) { ret = -E_INVAL; return true; }
            for (u64 fd = first; fd <= last; ++fd) {
                if (!fdGet(p, (int)fd)) continue;
                if (a[2] & CLOSE_RANGE_CLOEXEC) p->fds->cloexec[fd] = true;
                else closeFd(p, (int)fd);
            }
            ret = 0;
            return true;
        }
        case 285: {                                                                        // fallocate(fd, mode, off, len)
            FdHold fHold(p, (int)a[0]);
            Fd* f = fHold.f;
            if (!f) { ret = -E_BADF; return true; }
            if (f->kind == FD_MEMFD) {
                if (a[1] & ~1ull) { ret = -E_OPNOTSUPP; return true; }
                u64 want = a[2] + a[3];
                ret = (a[1] & 1) || shmSize(f->shm) >= want || shmResize(f->shm, want) ? 0 : -E_NOMEM;
                return true;
            }
            if (f->kind != FD_FILE) { ret = -E_NODEV; return true; }
            if (a[1] & ~1ull) { ret = -E_OPNOTSUPP; return true; }   // только обычное и KEEP_SIZE
            fs::Node* n = static_cast<fs::Node*>(f->node);
            u64 want = a[2] + a[3];
            ret = (a[1] & 1) || fs::sizeOf(n) >= want ? 0 : truncateNode(n, want);
            return true;
        }
        case 0: ret = rwChunked(p, (int)a[0], a[1], a[2], false, -1); return true;
        case 1: ret = rwChunked(p, (int)a[0], a[1], a[2], true, -1); return true;
        case 17: ret = rwChunked(p, (int)a[0], a[1], a[2], false, (i64)a[3]); return true;
        case 18: ret = rwChunked(p, (int)a[0], a[1], a[2], true, (i64)a[3]); return true;
        case 19: case 20: case 295: case 296: {                                            // readv, writev, preadv, pwritev
            int cnt = (int)a[2];
            if (cnt < 0 || cnt > 1024) { ret = -E_INVAL; return true; }
            bool write = nr == 20 || nr == 296;
            i64 pos = nr >= 295 ? (i64)a[3] : -1;
            i64 total = 0;
            for (int i = 0; i < cnt; ++i) {
                u64 v[2];
                if (!copyIn(p, v, a[1] + (u64)i * 16, 16)) { ret = total ? total : -E_FAULT; return true; }
                if (!v[1]) continue;
                i64 r = rwChunked(p, (int)a[0], v[0], v[1], write, pos >= 0 ? pos + total : -1);
                if (r < 0) { ret = total ? total : r; return true; }
                total += r;
                if ((u64)r < v[1]) break;
            }
            ret = total;
            return true;
        }
        case 8: {                                                                          // lseek
            FdHold fHold(p, (int)a[0]);
            Fd* f = fHold.f;
            if (!f) { ret = -E_BADF; return true; }
            if (f->kind == FD_TTY_IN || f->kind == FD_TTY_OUT || f->kind == FD_PIPE_R || f->kind == FD_PIPE_W) { ret = -E_SPIPE; return true; }
            if (f->kind == FD_SOCK || f->kind == FD_EPOLL) { ret = -E_SPIPE; return true; }
            i64 base = a[2] == 0 ? 0 : a[2] == 1 ? (i64)f->off : (i64)(f->kind == FD_TEXT ? f->textLen : f->kind == FD_FILE ? fs::sizeOf(static_cast<fs::Node*>(f->node)) :
                       f->kind == FD_MEMFD ? shmSize(f->shm) : 0);
            i64 np = base + (i64)a[1];
            if (a[2] > 2 || np < 0) { ret = -E_INVAL; return true; }
            f->off = (u64)np;
            ret = np;
            return true;
        }
        case 4: ret = statCommon(p, AT_FDCWD, a[0], 0, a[1], false); return true;                 // stat
        case 6: ret = statCommon(p, AT_FDCWD, a[0], AT_SYMLINK_NOFOLLOW, a[1], false); return true; // lstat
        case 5: ret = statCommon(p, (int)a[0], 0, AT_EMPTY_PATH, a[1], false); return true;        // fstat
        case 262: ret = statCommon(p, (int)a[0], a[1], (int)a[3], a[2], false); return true;      // newfstatat
        case 332: ret = statCommon(p, (int)a[0], a[1], (int)a[2], a[4], true); return true;       // statx
        case 217: ret = getdents(p, (int)a[0], a[1], a[2]); return true;
        case 21: case 269: case 439: {                                                     // access, faccessat(2)
            char lp[PATH_CAP];
            i64 r = pathArg(p, nr == 21 ? AT_FDCWD : (int)a[0], nr == 21 ? a[0] : a[1], lp);
            u8 vk;
            ret = r ? r : (virtualKind(lp, vk) || lookupLinux(p, lp, true) || !strcmp(lp, "/proc/self/exe")) ? 0 : -E_NOENT;
            return true;
        }
        case 79: {                                                                         // getcwd
            u64 n = strlen(p->cwd) + 1;
            if (a[1] < n) { ret = -E_RANGE; return true; }
            ret = copyOut(p, a[0], p->cwd, n) ? (i64)n : -E_FAULT;
            return true;
        }
        case 80: {                                                                         // chdir
            char lp[PATH_CAP], real[PATH_CAP];
            i64 r = pathArg(p, AT_FDCWD, a[0], lp);
            if (r) { ret = r; return true; }
            fs::Node* n = static_cast<fs::Node*>(lookupLinux(p, lp, true, real));
            ret = !n ? -E_NOENT : !n->isDir ? -E_NOTDIR : 0;
            if (!ret) scopy(p->cwd, real, PATH_CAP);
            return true;
        }
        case 81: {                                                                         // fchdir
            FdHold fHold(p, (int)a[0]);
            Fd* f = fHold.f;
            ret = !f ? -E_BADF : f->kind != FD_DIR && f->kind != FD_PROCDIR ? -E_NOTDIR : 0;
            if (!ret) scopy(p->cwd, f->path, PATH_CAP);
            return true;
        }
        case 83: ret = doMkdir(p, AT_FDCWD, a[0]); return true;
        case 258: ret = doMkdir(p, (int)a[0], a[1]); return true;
        case 84: ret = doUnlink(p, AT_FDCWD, a[0], AT_REMOVEDIR); return true;
        case 87: ret = doUnlink(p, AT_FDCWD, a[0], 0); return true;
        case 263: ret = doUnlink(p, (int)a[0], a[1], (int)a[2]); return true;
        case 82: ret = doRename(p, AT_FDCWD, a[0], AT_FDCWD, a[1]); return true;
        case 264: case 316: ret = doRename(p, (int)a[0], a[1], (int)a[2], a[3]); return true;
        case 86: ret = doLink(p, AT_FDCWD, a[0], AT_FDCWD, a[1], 0); return true;
        case 265: ret = doLink(p, (int)a[0], a[1], (int)a[2], a[3], (int)a[4]); return true;
        case 88: ret = doSymlink(p, a[0], AT_FDCWD, a[1]); return true;
        case 266: ret = doSymlink(p, a[0], (int)a[1], a[2]); return true;
        case 89: ret = readlink(p, AT_FDCWD, a[0], a[1], a[2]); return true;
        case 267: ret = readlink(p, (int)a[0], a[1], a[2], a[3]); return true;
        case 32: {                                                                         // dup
            FdHold fHold(p, (int)a[0]);
            Fd* f = fHold.f;
            if (!f) { ret = -E_BADF; return true; }
            fdRef(f);
            ret = fdInstall(p, f, false);
            if (ret < 0) fdPut(f);
            return true;
        }
        case 33: ret = dupTo(p, (int)a[0], (int)a[1], false); return true;
        case 292: ret = (int)a[0] == (int)a[1] ? -E_INVAL : dupTo(p, (int)a[0], (int)a[1], (a[2] & O_CLOEXEC) != 0); return true;
        case 72: {                                                                         // fcntl
            int fd = (int)a[0];
            FdHold fHold(p, fd);
            Fd* f = fHold.f;
            if (!f) { ret = -E_BADF; return true; }
            switch (a[1]) {
                case 0: case 1030: fdRef(f); ret = fdInstall(p, f, a[1] == 1030, (int)a[2]); if (ret < 0) fdPut(f); break;
                case 1: ret = p->fds->cloexec[fd] ? 1 : 0; break;
                case 2: p->fds->cloexec[fd] = a[2] & 1; ret = 0; break;
                case 3: ret = f->flags; break;
                case 4: f->flags = (f->flags & O_ACCMODE) | ((int)a[2] & ~O_ACCMODE); ret = 0; break;
                case 1031: case 1032: ret = Pipe::CAP; break;   // F_SETPIPE_SZ, F_GETPIPE_SZ: размер один
                case 5: case 36: {                              // F_GETLK, F_OFD_GETLK: чужих блокировок нет
                    // Ответ - l_type = F_UNLCK. Без него SQLite видел в своём же запросе F_WRLCK,
                    // считал базу занятой и ждал до минуты (IndexedDB и куки WebKit).
                    constexpr i16 F_UNLCK = 2;
                    ret = copyOut(p, a[2], &F_UNLCK, sizeof(F_UNLCK)) ? 0 : -E_FAULT;
                    break;
                }
                default: ret = 0; break;                        // поставить или снять блокировку: всегда можно
            }
            return true;
        }
        case 77: {                                                                         // ftruncate
            FdHold fHold(p, (int)a[0]);
            Fd* f = fHold.f;
            if (f && f->kind == FD_MEMFD) { ret = shmResize(f->shm, a[1]) ? 0 : -E_NOMEM; return true; }
            ret = !f ? -E_BADF : f->kind != FD_FILE ? -E_INVAL : truncateNode(static_cast<fs::Node*>(f->node), a[1]);
            return true;
        }
        case 76: {                                                                         // truncate
            char lp[PATH_CAP];
            i64 r = pathArg(p, AT_FDCWD, a[0], lp);
            fs::Node* n = r ? nullptr : static_cast<fs::Node*>(lookupLinux(p, lp, true));
            ret = r ? r : !n ? -E_NOENT : n->isDir ? -E_ISDIR : truncateNode(n, a[1]);
            return true;
        }
        case 40: {                                                                         // sendfile(out, in, off*, count)
            FdHold outHold(p, (int)a[0]);
            Fd* out = outHold.f;
            FdHold inHold(p, (int)a[1]);
            Fd* in = inHold.f;
            if (!out || !in) { ret = -E_BADF; return true; }
            u64 pos = 0;
            if (a[2] && !copyIn(p, &pos, a[2], 8)) { ret = -E_FAULT; return true; }
            u64 saved = in->off;
            if (a[2]) in->off = pos;
            u64 want = a[3] < IO_CHUNK ? a[3] : IO_CHUNK;
            char* tmp = static_cast<char*>(heap::kmalloc(want ? want : 1));
            if (!tmp) { ret = -E_NOMEM; return true; }
            i64 r = fdRead(p, in, tmp, want);
            if (r > 0) r = fdWrite(p, out, tmp, (u64)r);
            heap::kfree(tmp);
            if (a[2]) { u64 np = in->off; in->off = saved; if (!copyOut(p, a[2], &np, 8)) r = -E_FAULT; }
            ret = r;
            return true;
        }
        case 16: {                                                                         // ioctl
            FdHold fHold(p, (int)a[0]);
            Fd* f = fHold.f;
            if (!f) { ret = -E_BADF; return true; }
            bool tty = f->kind == FD_TTY_IN || f->kind == FD_TTY_OUT;
            if (tty) {
                ret = ttyIoctl(p, f->tty ? f->tty : p->tty, a[1], a[2]);
            } else if (a[1] == 0x541B && f->kind == FD_PIPE_R) {     // FIONREAD
                int v = (int)f->pipe->len;
                ret = copyOut(p, a[2], &v, 4) ? 0 : -E_FAULT;
            } else if (a[1] == 0x5421) {                             // FIONBIO
                int v = 0;
                if (!copyIn(p, &v, a[2], 4)) { ret = -E_FAULT; return true; }
                f->flags = v ? (f->flags | 0x800) : (f->flags & ~0x800);
                ret = 0;
            } else ret = -E_NOTTY;
            return true;
        }
        case 95: ret = 022; return true;                                                  // umask
        case 74: case 75: {                                                               // fsync, fdatasync
            FdHold fHold(p, (int)a[0]);
            Fd* f = fHold.f;
            ret = !f ? -E_BADF : f->kind != FD_FILE || fs::flushFile(static_cast<fs::Node*>(f->node)) ? 0 : -E_IO;
            return true;
        }
        case 162: fs::flushWrites(); ret = 0; return true;                                // sync
        case 90: case 91: case 92: case 93: case 94: case 260: case 268: case 280: case 235: ret = 0; return true;   // chmod/chown/utimes: владельцев у нас нет
        case 221: case 26: ret = 0; return true;                                          // fadvise64, msync
        default: return false;
    }
}
}
