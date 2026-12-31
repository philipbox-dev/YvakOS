// ЫвакОС - вызовы Linux про память (mmap и brk), время, сведения о системе и процессе.
#include "internal.hpp"
#include "sys.hpp"
#include "proc.hpp"
#include "path.hpp"
#include "../cpu/pit.hpp"
#include "../drivers/rtc.hpp"
#include "../fs/ramfs.hpp"
#include "../mem/heap.hpp"
#include "../mem/pmm.hpp"
#include "../net/tls.hpp"
#include "../sched/sched.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"
#include "../mem/vmm.hpp"

namespace yvak::lx {
namespace {
constexpr i64 UNIX_2000 = 946684800;
constexpr int MAP_SHARED = 1, MAP_FIXED = 0x10, MAP_ANON = 0x20, MAP_FIXED_NOREPLACE = 0x100000;
constexpr u64 IO_CHUNK = 64 * 1024;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
u8 protOf(u64 prot) { return (u8)((prot & 1 ? PR_READ : 0) | (prot & 2 ? PR_WRITE : 0) | (prot & 4 ? PR_EXEC : 0)); }

bool rangeFree(Proc* p, u64 a, u64 len) {
    MutexGuard g(p->mm->lk);
    for (int i = 0; i < p->mm->nvma; ++i) if (p->mm->vma[i].start < a + len && p->mm->vma[i].end > a) return false;
    return true;
}

// Содержимое файла в только что заведённую область (копией: общих страниц с ФС нет).
bool fillFromFile(Proc* p, Fd* f, u64 at, u64 len, u64 off) {
    fs::Node* n = static_cast<fs::Node*>(f->node);
    u64 size = fs::sizeOf(n);
    if (off >= size) return true;
    u64 want = size - off < len ? size - off : len;
    char* tmp = static_cast<char*>(heap::kmalloc(IO_CHUNK));
    if (!tmp) return false;
    bool ok = true;
    for (u64 done = 0; done < want && ok;) {
        u64 k = want - done < IO_CHUNK ? want - done : IO_CHUNK;
        i64 r = fs::readAt(n, off + done, tmp, k);
        if (r <= 0) break;
        ok = poke(p, at + done, tmp, (u64)r);
        done += (u64)r;
    }
    heap::kfree(tmp);
    return ok;
}

void noteImage(Proc* p, u64 at, u64 len, u64 off, const char* path);

i64 sysMmap(Proc* p, u64 addr, u64 len, u64 prot, int flags, int fd, u64 off) {
    if (!len || (off & (PAGE - 1))) return -E_INVAL;
    len = (len + PAGE - 1) & ~(PAGE - 1);
    FdHold hold(p, (flags & MAP_ANON) ? -1 : fd);
    Fd* f = nullptr;
    if (!(flags & MAP_ANON)) {
        f = hold.f;
        if (!f) return -E_BADF;
        if (f->kind == FD_ZERO) f = nullptr;              // /dev/zero - то же, что анонимная
        else if (f->kind != FD_FILE && f->kind != FD_MEMFD) return -19;   // ENODEV
        // Дескриптор только для чтения общую запись не даёт: Firefox это проверяет.
        else if (f->kind == FD_MEMFD && (flags & MAP_SHARED) && (prot & 2) && (f->flags & 3) == 0) return -E_ACCES;
    }
    // Кэш страниц файла - до замка памяти: под ним нельзя ждать ФС (порядок замков).
    Shm* fileShm = nullptr;
    if (f && f->kind == FD_FILE) {
        fileShm = fileCache(f->node, f->path);
        if (!fileShm) { klog::f("lx: %s - mmap %s: нет кэша файла\n", p->name, f->path); return -E_NOMEM; }
    }
    u64 at = 0;
    {
        // Выбор адреса и запись области - одним куском: иначе два потока, разом грузящие
        // библиотеки, получали один адрес, и у второго mmap отвечал ENOMEM.
        MutexGuard g(p->mm->lk);
        if (flags & (MAP_FIXED | MAP_FIXED_NOREPLACE)) {
            if ((addr & (PAGE - 1)) || addr + len < addr || addr + len > USER_TOP) { shmPut(fileShm); return -E_INVAL; }
            if (flags & MAP_FIXED_NOREPLACE) { if (!rangeFree(p, addr, len)) { shmPut(fileShm); return -E_EXIST; } }
            else vmaRemove(p, addr, addr + len);
            at = addr;
        } else {
            if (addr && !(addr & (PAGE - 1)) && addr + len < (1ull << 47) && rangeFree(p, addr, len)) at = addr;
            if (!at) at = vmaPick(p, len);
            if (!at) { shmPut(fileShm); return -E_NOMEM; }
        }
        if (fileShm) {
            // Файл: окно в кэш его страниц. Частное с записью - копия страницы при обращении.
            // Общая запись в файл (MAP_SHARED с записью) на диск не попадёт.
            // Кэш файла общий на все программы. Общая запись в него меняла бы libc всем
            // сразу, поэтому общая запись - только в файл, открытый на запись (O_RDWR):
            // libc и прочее с корня только для чтения так не открыть. Это нужно ORC
            // (GStreamer): он пишет код через одно окно файла и исполняет через другое,
            // с копией вместо общей страницы браузер падал на первом звонке.
            bool openedRw = f && (f->flags & 3) == 2;
            bool priv = !(flags & MAP_SHARED) || ((protOf(prot) & PR_WRITE) && !openedRw);
            bool ok = vmaAddShared(p, at, at + len, protOf(prot), fileShm, off, priv);
            shmPut(fileShm);
            if (!ok) {
                klog::f("lx: %s - mmap %s (%p+%u КБ): окно не встало, областей %d\n", p->name, f->path,
                        (void*)at, (unsigned)(len >> 10), p->mm->nvma);
                return -E_NOMEM;
            }
            if (prot & 4) noteImage(p, at, len, off, f->path);
            return (i64)at;
        }
        if (flags & MAP_SHARED) {
            // Общая память: memfd - его страницы; анонимная - новый объект (общий после fork).
            Shm* sh = f && f->kind == FD_MEMFD ? f->shm : !f ? shmNew(len) : nullptr;
            if (sh) {
                if (f && off + len > shmSize(sh) && !shmResize(sh, off + len)) return -E_NOMEM;
                bool ok = vmaAddShared(p, at, at + len, protOf(prot), sh, off);
                if (!f) shmPut(sh);                           // ссылку держит область
                return ok ? (i64)at : -E_NOMEM;
            }
        }
        if (!vmaAdd(p, at, at + len, protOf(prot), VK_ANON)) {
            klog::f("lx: %s - mmap %u КБ не встал (областей %d)\n", p->name, (unsigned)(len >> 10), p->mm->nvma);
            return -E_NOMEM;
        }
    }
    // Дальше без замка: заполнение из файла читает ФС.
    if (f && f->kind == FD_MEMFD) {
        for (u64 x = 0; x < len && off + x < shmSize(f->shm); x += PAGE) {
            u64 ph = shmPage(f->shm, (off + x) / PAGE);
            if (ph) poke(p, at + x, pmm::phys2virt(ph), PAGE);
        }
    } else if (f && !fillFromFile(p, f, at, len, off)) { vmaRemove(p, at, at + len); return -E_NOMEM; }
    return (i64)at;
}

// Исполняемые окна файлов (библиотеки): по ним журнал ошибок называет, где упало.
struct ImageNote { int pid; u64 start, end, off; char path[96]; };
constexpr int MAX_NOTES = 2048;
ImageNote g_notes[MAX_NOTES];
int g_noteNext = 0;

void noteImage(Proc* p, u64 at, u64 len, u64 off, const char* path) {
    ImageNote& n = g_notes[g_noteNext++ % MAX_NOTES];
    n.pid = p->pid; n.start = at; n.end = at + len; n.off = off;
    scopy(n.path, path, sizeof(n.path));
}

// /tmp живёт в памяти. Если сказать про него "свободно 16 ГБ", WebKit заводит дисковый
// кэш на гигабайт и держит его там же, в памяти. Для /tmp отвечаем как tmpfs: всего
// TMP_BYTES, свободно - половина. Остальное - как ext4 на 32 ГБ.
constexpr u64 TMP_BYTES = 512ull << 20, TMPFS_MAGIC = 0x01021994, EXT4_MAGIC = 0xEF53;

bool onTmp(Proc* p, int nr, u64 arg) {
    char lp[PATH_CAP];
    if (nr == 138) {
        if (!p->fds || arg >= (u64)MAX_FD || !p->fds->f[arg]) return false;
        const char* src = p->fds->f[arg]->path;
        int i = 0;
        for (; src[i] && i < PATH_CAP - 1; ++i) lp[i] = src[i];
        lp[i] = 0;
    } else {
        char up[PATH_CAP];
        if (strIn(p, up, arg, sizeof(up)) <= 0 || linuxPathOf(p, AT_FDCWD, up, lp)) return false;
    }
    return !strncmp(lp, "/tmp", 4) && (lp[4] == 0 || lp[4] == '/');
}

i64 sysStatfs(Proc* p, int nr, u64 arg, u64 buf) {
    u64 st[15] = {};
    st[1] = 4096; st[8] = 255; st[9] = 4096;
    if (onTmp(p, nr, arg)) {
        st[0] = TMPFS_MAGIC; st[2] = TMP_BYTES / 4096; st[3] = st[4] = st[2] / 2;
        st[5] = 1u << 16; st[6] = 1u << 15;
    } else {
        st[0] = EXT4_MAGIC; st[2] = 8ull << 20; st[3] = 4ull << 20; st[4] = 4ull << 20;
        st[5] = 1u << 20; st[6] = 1u << 19;
    }
    return copyOut(p, buf, st, 120) ? 0 : -E_FAULT;
}

// mremap: уменьшить на месте, увеличить на месте (если сзади свободно) или переехать
// (MREMAP_MAYMOVE) с переносом страниц. Общую память (memfd) не двигаем.
i64 sysMremap(Proc* p, u64 old, u64 oldLen, u64 newLen, int flags, u64 newAddr) {
    constexpr int MAYMOVE = 1, FIXED = 2;
    if ((old & (PAGE - 1)) || !newLen) return -E_INVAL;
    oldLen = (oldLen + PAGE - 1) & ~(PAGE - 1);
    newLen = (newLen + PAGE - 1) & ~(PAGE - 1);
    if (oldLen + old < old || newLen > USER_TOP) return -E_INVAL;
    // Весь вызов под замком памяти (он рекурсивный): иначе соседний поток мог
    // снять или подменить область между vmaFind и переносом страниц.
    MutexGuard g(p->mm->lk);
    int i = vmaFind(p, old);
    if (i < 0) return -14;
    Vma v = p->mm->vma[i];
    if (v.shm || old + oldLen > v.end) return -E_INVAL;
    if (newLen <= oldLen && !(flags & FIXED)) { if (newLen < oldLen) vmaRemove(p, old + newLen, old + oldLen); return (i64)old; }
    if (!(flags & FIXED) && old + newLen < (1ull << 47) && rangeFree(p, old + oldLen, newLen - oldLen)) {
        if (vmaAdd(p, old + oldLen, old + newLen, v.prot, v.kind)) return (i64)old;
    }
    if (!(flags & MAYMOVE)) return -E_NOMEM;
    u64 at = (flags & FIXED) ? newAddr : vmaPick(p, newLen);
    if (!at || (at & (PAGE - 1)) || at + newLen < at || at + newLen > USER_TOP) return -E_NOMEM;
    if (flags & FIXED) vmaRemove(p, at, at + newLen);
    if (!vmaAdd(p, at, at + newLen, v.prot, v.kind)) return -E_NOMEM;
    // Переносим заведённые страницы копией (страниц, которых не было, и не будет).
    u64 n = oldLen < newLen ? oldLen : newLen;
    for (u64 off = 0; off < n; off += PAGE) {
        void* src = vmm::userPage(p->mm->cr3, old + off);
        if (!src) continue;
        void* dst = vmm::mapUserPageIn(p->mm->cr3, at + off);
        if (!dst) return -E_NOMEM;
        memcpy(dst, src, PAGE);
    }
    vmaRemove(p, old, old + oldLen);
    return (i64)at;
}

i64 sysBrk(Proc* p, u64 want) {
    Mm* m = p->mm;
    MutexGuard g(m->lk);
    if (want > USER_TOP) return (i64)m->brkCur;
    if (want < m->brkStart) return (i64)m->brkCur;
    u64 oldTop = (m->brkCur + PAGE - 1) & ~(PAGE - 1), newTop = (want + PAGE - 1) & ~(PAGE - 1);
    if (newTop > oldTop) {
        if (!rangeFree(p, oldTop, newTop - oldTop)) return (i64)m->brkCur;
        int i = oldTop > m->brkStart ? vmaFind(p, oldTop - 1) : -1;
        if (i >= 0 && m->vma[i].kind == VK_HEAP && m->vma[i].end == oldTop) m->vma[i].end = newTop;
        else if (!vmaAdd(p, oldTop, newTop, PR_READ | PR_WRITE, VK_HEAP)) return (i64)m->brkCur;
    } else if (newTop < oldTop) {
        vmaRemove(p, newTop, oldTop);
    }
    m->brkCur = want;
    return (i64)want;
}

i64 sysUname(Proc* p, u64 buf) {
    char u[6][65] = {};
    scopy(u[0], "Linux", 65); scopy(u[1], "yvakos", 65); scopy(u[2], "6.1.0-yvakos", 65);
    scopy(u[3], "#1 YvakOS", 65); scopy(u[4], "x86_64", 65); scopy(u[5], "(none)", 65);
    return copyOut(p, buf, u, sizeof(u)) ? 0 : -E_FAULT;
}

i64 sysClock(Proc* p, int clk, u64 ts) {
    u64 us = clk == 0 || clk == 8 ? nowUs() : monoUs();   // REALTIME и REALTIME_ALARM - настенное
    u64 v[2] = { us / 1000000, (us % 1000000) * 1000 };
    return copyOut(p, ts, v, 16) ? 0 : -E_FAULT;
}

i64 sleepUntil(Task* t, u64 deadline) {
    int spins = 64;   // сразу спим, а не крутимся
    while (monoUs() < deadline) {
        if (interrupted(t)) return -E_INTR;
        u64 left = (deadline - monoUs()) / 1000;
        if (left > 2) sched::nap(left > 50 ? 50 : (u32)left);
        else waitTick(t, spins);
    }
    return 0;
}

i64 sysNanosleep(Proc* p, Task* t, int clk, bool abs, u64 req) {
    u64 v[2];
    if (!copyIn(p, v, req, 16)) return -E_FAULT;
    u64 us = v[0] * 1000000 + v[1] / 1000;
    u64 deadline;
    if (!abs) deadline = monoUs() + us;
    else if (clk == 0) deadline = monoUs() + (us > nowUs() ? us - nowUs() : 0);
    else deadline = us;
    return sleepUntil(t, deadline);
}

i64 sysPrlimit(Proc* p, int res, u64 oldp) {
    if (!oldp) return 0;
    u64 v[2] = { ~0ull, ~0ull };
    if (res == 3) v[0] = v[1] = 8ull << 20;   // RLIMIT_STACK
    if (res == 7) v[0] = v[1] = MAX_FD;       // RLIMIT_NOFILE
    return copyOut(p, oldp, v, 16) ? 0 : -E_FAULT;
}

i64 sysRandom(Proc* p, u64 buf, u64 n) {
    u8 tmp[256];
    u64 done = 0;
    while (done < n) {
        u64 k = n - done < sizeof(tmp) ? n - done : sizeof(tmp);
        net::tls::randomBytes(tmp, (int)k);
        if (!copyOut(p, buf + done, tmp, k)) return done ? (i64)done : -E_FAULT;
        done += k;
    }
    return (i64)done;
}

i64 sysSysinfo(Proc* p, u64 buf) {
    u8 si[112] = {};
    u64 up = monoUs() / 1000000, total = 4ull << 30, freeRam = 2ull << 30;
    u16 procs = 1;
    u32 unit = 1;
    memcpy(si, &up, 8); memcpy(si + 32, &total, 8); memcpy(si + 40, &freeRam, 8);
    memcpy(si + 80, &procs, 2); memcpy(si + 104, &unit, 4);
    return copyOut(p, buf, si, sizeof(si)) ? 0 : -E_FAULT;
}

i64 sysPrctl(Proc* p, Task* t, u64 op, u64 arg) {
    if (op == 15) {                                         // PR_SET_NAME: имя потока; главного - и процесса
        char n[16];
        if (strIn(p, n, arg, sizeof(n)) < 0 && !n[0]) return -E_FAULT;
        n[15] = 0;
        scopy(t->name, n, sizeof(t->name));
        if (t->tid == p->pid) scopy(p->name, n, sizeof(p->name));
        return 0;
    }
    if (op == 16) { char n[16] = {}; scopy(n, t->name[0] ? t->name : p->name, 16); return copyOut(p, arg, n, 16) ? 0 : -E_FAULT; }
    return 0;                                               // остальное: "принято"
}
}  // namespace

u64 nowUs() {
    static u64 bootUnix = 0, bootTicks = 0;
    static i64 bootShift = 0;
    u64 hz = pit::hz() ? pit::hz() : 1000;
    if (!bootUnix) { bootUnix = (u64)(rtc::epoch() + UNIX_2000); bootTicks = pit::ticks(); bootShift = rtc::shiftMs(); }
    return bootUnix * 1000000 + (pit::ticks() - bootTicks) * 1000000 / hz + (u64)((rtc::shiftMs() - bootShift) * 1000);
}
u64 monoUs() { u64 hz = pit::hz() ? pit::hz() : 1000; return pit::ticks() * 1000000 / hz; }

bool whereIs(int pid, u64 addr, char* out, int cap) {
    for (const ImageNote& n : g_notes)
        if (n.pid == pid && addr >= n.start && addr < n.end) {
            int k = 0;
            for (const char* s = n.path; *s && k < cap - 24; ++s) out[k++] = *s;
            out[k++] = '+'; out[k++] = '0'; out[k++] = 'x';
            u64 v = addr - n.start + n.off;
            char h[17]; int m = 0;
            do { h[m++] = "0123456789abcdef"[v & 15]; v >>= 4; } while (v);
            while (m) out[k++] = h[--m];
            out[k] = 0;
            return true;
        }
    return false;
}

// Профиль (linux debug): куда попадает таймер, пока работают программы Linux.
namespace {
struct ProfSlot { const char* lib; u32 nr; u64 hits; };
constexpr int PROF = 64;
ProfSlot g_prof[PROF];
Lock g_profLk;
}

void stackTrace(Proc* p, u64 rsp, const char* why) {
    klog::f("lx: %s (pid %d) - %s, адреса на стеке:\n", p->name, p->pid, why);
    int shown = 0;
    for (int i = 0; i < 512 && shown < 16; ++i) {
        u64 v;
        u64 a = rsp + (u64)i * 8;
        // Читаем через таблицы страниц самого процесса: зовут и из чужого потока (linux debug).
        auto* pg = static_cast<const u8*>(vmm::userPage(p->mm->cr3, a & ~0xFFFull));
        if (!pg) break;
        memcpy(&v, pg + (a & 0xFFF), 8);
        char w[160];
        if (whereIs(p->pid, v, w, sizeof(w))) { klog::f("    %s\n", w); ++shown; }
    }
}

void profileHit(int pid, u64 rip, bool user, u32 nr) {
    const char* lib = nullptr;
    if (user) {
        for (const ImageNote& n : g_notes) if (n.pid == pid && rip >= n.start && rip < n.end) { lib = n.path; break; }
        if (!lib) lib = "?";
    }
    Guard g(g_profLk);
    for (ProfSlot& s : g_prof) {
        if (s.hits && s.lib == lib && (user || s.nr == nr)) { ++s.hits; return; }
        if (!s.hits) { s.lib = lib; s.nr = nr; s.hits = 1; return; }
    }
}

void profileDump() {
    ProfSlot copy[PROF];
    { Guard g(g_profLk); for (int i = 0; i < PROF; ++i) { copy[i] = g_prof[i]; g_prof[i] = ProfSlot{}; } }
    u64 total = 0;
    for (const ProfSlot& s : copy) total += s.hits;
    if (!total) return;
    klog::f("lx: профиль, тиков %u\n", (unsigned)total);
    for (int k = 0; k < 12; ++k) {
        int best = -1;
        for (int i = 0; i < PROF; ++i) if (copy[i].hits && (best < 0 || copy[i].hits > copy[best].hits)) best = i;
        if (best < 0) break;
        const ProfSlot& s = copy[best];
        if (s.lib) klog::f("  %u%% %s\n", (unsigned)(s.hits * 100 / total), s.lib);
        else klog::f("  %u%% ядро, вызов %u\n", (unsigned)(s.hits * 100 / total), s.nr);
        copy[best].hits = 0;
    }
}

bool miscSyscall(Proc* p, Task* t, u64 nr, const u64* a, i64& ret) {
    switch (nr) {
        case 9: ret = sysMmap(p, a[0], a[1], a[2], (int)a[3], (int)a[4], a[5]); return true;
        case 10: ret = vmaProtect(p, a[0], a[0] + a[1], protOf(a[2])) ? 0 : -E_NOMEM; return true;
        case 11: if (a[0] & (PAGE - 1)) { ret = -E_INVAL; return true; } vmaRemove(p, a[0], a[0] + a[1]); ret = 0; return true;
        case 12: ret = sysBrk(p, a[0]); return true;
        case 25: ret = sysMremap(p, a[0], a[1], a[2], (int)a[3], a[4]); return true;
        case 28: {                                          // madvise
            constexpr u64 MADV_DONTNEED = 4;
            if (a[0] & (PAGE - 1)) { ret = -E_INVAL; return true; }
            if (a[2] == MADV_DONTNEED) vmaDiscard(p, a[0], a[0] + a[1]);
            ret = 0;                                        // остальные советы - только подсказки
            return true;
        }
        case 27: {                                          // mincore: Mesa так проверяет, живой ли указатель
            if (a[0] & (PAGE - 1)) { ret = -E_INVAL; return true; }
            u64 pages = (a[1] + PAGE - 1) / PAGE;
            if (pages > 4096) pages = 4096;
            u8 vec[4096];
            MutexGuard g(p->mm->lk);
            for (u64 i = 0; i < pages; ++i) {
                if (vmaFind(p, a[0] + i * PAGE) < 0) { ret = -E_NOMEM; return true; }
                vec[i] = 1;
            }
            ret = copyOut(p, a[2], vec, pages) ? 0 : -E_FAULT;
            return true;
        }
        case 24: sched::yield(); ret = 0; return true;
        case 35: ret = sysNanosleep(p, t, 1, false, a[0]); return true;
        case 230: ret = sysNanosleep(p, t, (int)a[0], a[1] & 1, a[2]); return true;
        case 63: ret = sysUname(p, a[0]); return true;
        case 96: { u64 us = nowUs(); u64 v[2] = { us / 1000000, us % 1000000 }; ret = a[0] && !copyOut(p, a[0], v, 16) ? -E_FAULT : 0; return true; }
        case 201: { u64 s = nowUs() / 1000000; ret = a[0] && !copyOut(p, a[0], &s, 8) ? -E_FAULT : (i64)s; return true; }
        case 228: ret = sysClock(p, (int)a[0], a[1]); return true;
        case 229: { u64 v[2] = { 0, 1000000 }; ret = a[1] && !copyOut(p, a[1], v, 16) ? -E_FAULT : 0; return true; }
        case 158:                                           // arch_prctl
            // ARCH_SET_FS: и в задачу, а не только в исполнитель. При следующем входе в задачу
            // FS берётся из t->fsBase; без этого поток Go после первого ожидания получал TLS
            // родителя (так Go ставит TLS новым потокам, а glibc - через CLONE_SETTLS).
            if (a[0] == 0x1002) {
                if (a[1] >= (1ull << 47)) { ret = -E_PERM; return true; }
                if (t) t->fsBase = a[1];
                sched::setFsBase(a[1]);
                ret = 0;
                return true;
            }
            if (a[0] == 0x1001) {                           // ARCH_SET_GS
                if (a[1] >= USER_TOP) { ret = -E_PERM; return true; }
                if (t) t->gsBase = a[1];
                sched::setGsBase(a[1]);
                ret = 0;
                return true;
            }
            if (a[0] == 0x1004) { u64 v = sched::gsBase(); ret = copyOut(p, a[1], &v, 8) ? 0 : -E_FAULT; return true; }
            if (a[0] == 0x1003) { u64 v = sched::fsBase(); ret = copyOut(p, a[1], &v, 8) ? 0 : -E_FAULT; return true; }
            ret = -E_INVAL;
            return true;
        case 97: ret = sysPrlimit(p, (int)a[0], a[1]); return true;
        case 302: ret = sysPrlimit(p, (int)a[1], a[3]); return true;
        case 160: ret = 0; return true;                     // setrlimit
        case 318: ret = sysRandom(p, a[0], a[1]); return true;
        case 99: ret = sysSysinfo(p, a[0]); return true;
        case 98: { u8 ru[144] = {}; ret = copyOut(p, a[1], ru, sizeof(ru)) ? 0 : -E_FAULT; return true; }
        case 100: { u64 tm[4] = {}; if (a[0]) copyOut(p, a[0], tm, 32); ret = (i64)(monoUs() / 10000); return true; }
        case 157: ret = sysPrctl(p, t, a[0], a[1]); return true;
        case 204: { u64 m = lxCpuCount() >= 64 ? ~0ull : (1ull << lxCpuCount()) - 1; ret = a[1] < 8 ? -E_INVAL : copyOut(p, a[2], &m, 8) ? 8 : -E_FAULT; return true; }
        case 203: ret = 0; return true;                     // sched_setaffinity
        case 187: ret = 0; return true;                     // readahead: только совет
        case 303: ret = -E_OPNOTSUPP; return true;          // name_to_handle_at
        case 102: case 104: case 107: case 108: case 115: ret = 0; return true;   // uid, gid, euid, egid, getgroups
        case 105: case 106: case 113: case 114: case 116: case 117: case 119: case 122: case 123: ret = 0; return true;
        case 118: case 120: {                               // getresuid, getresgid
            u32 z = 0;
            ret = copyOut(p, a[0], &z, 4) && copyOut(p, a[1], &z, 4) && copyOut(p, a[2], &z, 4) ? 0 : -E_FAULT;
            return true;
        }
        case 37: {                                          // alarm(сек): прежний остаток
            u64 now = monoUs(), left = p->alarmAt > now ? (p->alarmAt - now + 999999) / 1000000 : 0;
            p->alarmEvery = 0;
            p->alarmAt = a[0] ? now + a[0] * 1000000 : 0;
            ret = (i64)left;
            return true;
        }
        case 36: case 38: {                                 // getitimer, setitimer: только ITIMER_REAL
            if (a[0] != 0) { ret = 0; return true; }   // ITIMER_VIRTUAL и PROF: принято, но не идут
            u64 now = monoUs(), left = p->alarmAt > now ? p->alarmAt - now : 0;
            u64 cur[4] = { p->alarmEvery / 1000000, p->alarmEvery % 1000000, left / 1000000, left % 1000000 };
            u64 old = nr == 36 ? a[1] : a[2];
            if (old && !copyOut(p, old, cur, 32)) { ret = -E_FAULT; return true; }
            if (nr == 38 && a[1]) {
                u64 v[4];
                if (!copyIn(p, v, a[1], 32)) { ret = -E_FAULT; return true; }
                u64 val = v[2] * 1000000 + v[3];
                p->alarmEvery = v[0] * 1000000 + v[1];
                p->alarmAt = val ? now + val : 0;
            }
            ret = 0;
            return true;
        }
        case 137: case 138: ret = sysStatfs(p, (int)nr, a[0], a[1]); return true;   // statfs, fstatfs
        case 140: ret = 20; return true;                    // getpriority: nice 0 (ядро отдаёт 20 - nice)
        case 141: ret = 0; return true;                     // setpriority
        case 73: ret = 0; return true;                      // flock: одна машина, одна ФС - не спорим
        case 239: {                                         // get_mempolicy: узел памяти один, MPOL_DEFAULT
            const i32 mode = 0;
            ret = !a[0] || copyOut(p, a[0], &mode, sizeof(mode)) ? 0 : -E_FAULT;
            return true;
        }
        case 188: case 189: case 190: ret = -95; return true;   // setxattr: EOPNOTSUPP
        case 191: case 192: case 193: ret = -61; return true;   // getxattr: ENODATA
        case 194: case 195: case 196: ret = 0; return true;     // listxattr: пусто
        case 142: case 144: ret = 0; return true;           // sched_setparam, sched_setscheduler: свой у нас один
        case 143: { int z = 0; ret = copyOut(p, a[1], &z, 4) ? 0 : -E_FAULT; return true; }   // sched_getparam
        case 145: case 146: case 147: ret = 0; return true; // getscheduler (SCHED_OTHER), приоритеты 0..0
        case 148: { u64 ts[2] = { 0, 10000000 }; ret = copyOut(p, a[1], ts, 16) ? 0 : -E_FAULT; return true; }
        case 149: case 150: case 151: case 152: ret = 0; return true;   // mlock и друзья: страницы и так не уходят
        case 434: ret = -E_NOSYS; return true;              // pidfd_open: glib обойдётся SIGCHLD и wait
        case 253: case 254: case 255: case 294: ret = -E_NOSYS; return true;   // inotify: следить за файлами не умеем
        case 273: ret = 0; return true;                     // set_robust_list
        case 334: ret = -E_NOSYS; return true;              // rseq: libc обходится без него
        case 435: ret = -E_NOSYS; return true;              // clone3: libc откатится на clone
        default: return false;
    }
}
}

