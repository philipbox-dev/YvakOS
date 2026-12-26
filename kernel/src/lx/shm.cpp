// ЫвакОС - общая память программ Linux: объект из страниц (Shm) за memfd_create и
// MAP_SHARED. Страницы принадлежат объекту: процессы отображают одни и те же физические
// страницы (бит P_SHARED в таблице), поэтому fork и передача memfd через сокет дают
// настоящую общую память (Wayland, WebKit).
#include "internal.hpp"
#include "../mem/heap.hpp"
#include "../mem/pmm.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"
#include "../lib/klog.hpp"

namespace yvak::lx {
struct Shm {
    int refs = 1;
    u64 size = 0;
    u64* pages = nullptr;            // физические адреса, 0 - страницы ещё нет
    u64 cap = 0;                     // мест в pages
    Lock lk;
    fs::Node* src = nullptr;         // кэш файла: страницы читаются отсюда
    u64 gen = 0;                     // правок файла: прочитанное до правки в кэш не кладём
};

namespace {
constexpr u64 MAX_SHM = 4ull << 30;
volatile u64 g_filePages = 0;    // страниц, прочитанных в кэш файлов (их можно отдать)

bool grow(Shm* s, u64 npages) {
    if (npages <= s->cap) return true;
    u64 nc = s->cap ? s->cap : 16;
    while (nc < npages) nc *= 2;
    u64* np = static_cast<u64*>(heap::kmalloc(nc * 8));
    if (!np) return false;
    memset(np, 0, nc * 8);
    if (s->pages) { memcpy(np, s->pages, s->cap * 8); heap::kfree(s->pages); }
    s->pages = np;
    s->cap = nc;
    return true;
}

// Копирование в объект и из него по страницам (через прямое отображение памяти ядра).
i64 copyShm(Shm* s, u64 off, char* buf, u64 n, bool write) {
    u64 done = 0;
    while (done < n) {
        u64 pos = off + done, in = pos & (PAGE - 1);
        u64 k = PAGE - in < n - done ? PAGE - in : n - done;
        u64 ph = shmPage(s, pos / PAGE);
        if (!ph) return done ? (i64)done : -E_NOMEM;
        u8* page = static_cast<u8*>(pmm::phys2virt(ph));
        if (write) memcpy(page + in, buf + done, k);
        else memcpy(buf + done, page + in, k);
        done += k;
    }
    return (i64)done;
}
}  // namespace

Shm* shmNew(u64 size) {
    void* m = heap::kmalloc(sizeof(Shm));
    if (!m) return nullptr;
    Shm* s = new (m) Shm();
    if (!shmResize(s, size)) { heap::kfree(m); return nullptr; }
    return s;
}
void shmRef(Shm* s) { if (s) __atomic_add_fetch(&s->refs, 1, __ATOMIC_ACQ_REL); }
void shmPut(Shm* s) {
    if (!s || __atomic_sub_fetch(&s->refs, 1, __ATOMIC_ACQ_REL) > 0) return;
    u64 freed = 0;
    for (u64 i = 0; i < s->cap; ++i) if (s->pages[i]) { pmm::free(s->pages[i]); ++freed; }
    if (s->src) __atomic_sub_fetch(&g_filePages, freed, __ATOMIC_ACQ_REL);
    if (s->pages) heap::kfree(s->pages);
    heap::kfree(s);
}
u64 shmSize(Shm* s) { return s->size; }
int shmRefs(Shm* s) { return __atomic_load_n(&s->refs, __ATOMIC_ACQUIRE); }
i64 shmCopy(Shm* s, u64 off, void* out, u64 n) {
    if (off >= s->size) return 0;
    if (n > s->size - off) n = s->size - off;
    return copyShm(s, off, static_cast<char*>(out), n, false);
}

bool shmFill(Shm* s, void* nodeP, u64 size) {
    for (u64 off = 0; off < size;) {
        u64 ph = shmPage(s, off / PAGE);
        if (!ph) return false;
        u64 in = off & (PAGE - 1), k = PAGE - in < size - off ? PAGE - in : size - off;
        i64 r = fs::readAt(static_cast<fs::Node*>(nodeP), off, static_cast<u8*>(pmm::phys2virt(ph)) + in, k);
        if (r <= 0) return false;
        off += (u64)r;
    }
    return true;
}

bool shmResize(Shm* s, u64 size) {
    if (size > MAX_SHM) return false;
    Guard g(s->lk);
    u64 np = (size + PAGE - 1) / PAGE;
    if (!grow(s, np)) return false;
    ++s->gen;
    // Укоротили: хвостовые страницы держим до конца объекта (их могли отобразить).
    s->size = size;
    return true;
}

namespace {
// Кусок файла с диска: страницы [first, first + n).
struct Run { u64 first = 0, n = 0, gen = 0, got = 0; u8* buf = nullptr; };

// Что читать вокруг страницы index (под s->lk). Если предыдущая страница уже есть, файл
// читают по порядку (загрузка библиотеки): берём 1 МБ вперёд, иначе 128 КБ.
Run planRun(Shm* s, u64 index) {
    constexpr u64 RUN_SEQ = 256, RUN_RANDOM = 32;
    Run r;
    u64 limit = index > 0 && s->pages[index - 1] ? RUN_SEQ : RUN_RANDOM;
    r.first = index; r.gen = s->gen;
    while (r.n < limit && index + r.n < s->cap && !s->pages[index + r.n] && (index + r.n) * PAGE < s->size) ++r.n;
    if (!r.n) r.n = 1;
    return r;
}

// Прочитать кусок (без s->lk). Не дочитали - сбой диска: остаются только целые страницы,
// иначе нули под видом файла лежали бы в кэше до выключения. Хвост файла - не сбой.
bool readRun(Shm* s, Run& r, u64 size) {
    r.buf = static_cast<u8*>(heap::kmalloc(r.n * PAGE));
    if (!r.buf) { r.n = 1; r.buf = static_cast<u8*>(heap::kmalloc(PAGE)); }
    if (!r.buf) return false;
    u64 off = r.first * PAGE, want = r.n * PAGE;
    if (off + want > size) want = size > off ? size - off : 0;
    while (r.got < want) {               // readAt на FAT отдаёт кусками, до границы кластера
        i64 k = fs::readAt(s->src, off + r.got, r.buf + r.got, want - r.got);
        if (k <= 0) break;
        r.got += (u64)k;
    }
    if (r.got < want) {
        klog::f("lx: файл прочитан не весь: %llu из %llu байт с %llu\n", r.got, want, off);
        r.n = r.got / PAGE;
    }
    return r.n > 0;
}

void storeRun(Shm* s, const Run& r) {
    for (u64 i = 0; i < r.n && r.first + i < s->cap; ++i) {
        if (s->pages[r.first + i]) continue;
        u64 ph = pmm::alloc();
        if (!ph) return;
        u8* page = static_cast<u8*>(pmm::phys2virt(ph));
        u64 at = i * PAGE, k = r.got > at ? (r.got - at < PAGE ? r.got - at : PAGE) : 0;
        if (k) memcpy(page, r.buf + at, k);
        if (k < PAGE) memset(page + k, 0, PAGE - k);
        s->pages[r.first + i] = ph;
        __atomic_add_fetch(&g_filePages, 1, __ATOMIC_ACQ_REL);
    }
}
}

// Диск читаем без замка объекта: раньше, пока один процесс тянул мегабайт библиотеки,
// остальные ждали даже те её страницы, что давно в памяти.
u64 shmPage(Shm* s, u64 index) {
    for (;;) {
        Run r;
        u64 size;
        {
            Guard g(s->lk);
            if (!grow(s, index + 1)) return 0;
            if (s->pages[index]) return s->pages[index];
            if (!s->src) {
                u64 ph = pmm::alloc();
                if (!ph) return 0;
                memset(pmm::phys2virt(ph), 0, PAGE);
                s->pages[index] = ph;
                return ph;
            }
            r = planRun(s, index);
            size = s->size;
        }
        bool ok = readRun(s, r, size);
        Guard g(s->lk);
        bool same = r.gen == s->gen;     // файл правили, пока читали: читаем заново
        if (ok && same) storeRun(s, r);
        if (r.buf) heap::kfree(r.buf);
        if (same || s->pages[index]) return s->pages[index];
    }
}

namespace {
struct CacheEntry { fs::Node* node; u64 size; u32 mtime; char path[PATH_CAP]; Shm* shm; u64 lastUse; };
constexpr int MAX_CACHE = 512;
CacheEntry g_cache[MAX_CACHE];
Lock g_cacheLk;
u64 g_useClock = 0;              // под g_cacheLk: чем больше, тем свежее

// Самый давний файл кэша, которым сейчас никто не пользуется (ссылка только у кэша), или -1.
int oldestUnused() {
    int best = -1;
    for (int i = 0; i < MAX_CACHE; ++i) {
        CacheEntry& e = g_cache[i];
        if (!e.shm || __atomic_load_n(&e.shm->refs, __ATOMIC_ACQUIRE) != 1) continue;
        if (best < 0 || e.lastUse < g_cache[best].lastUse) best = i;
    }
    return best;
}
}

Shm* fileCache(void* nodeP, const char* path) {
    fs::Node* n = static_cast<fs::Node*>(nodeP);
    u64 size = fs::sizeOf(n);
    Guard g(g_cacheLk);
    int freeSlot = -1;
    for (int i = 0; i < MAX_CACHE; ++i) {
        CacheEntry& e = g_cache[i];
        if (!e.shm) { if (freeSlot < 0) freeSlot = i; continue; }
        if (e.node == n && e.size == size && e.mtime == n->mtime && !strcmp(e.path, path)) { e.lastUse = ++g_useClock; shmRef(e.shm); return e.shm; }
    }
    Shm* s = shmNew(size);
    if (!s) return nullptr;
    s->src = n;
    if (freeSlot < 0) {                       // места нет: выбросим самый давний
        int old = oldestUnused();
        freeSlot = old >= 0 ? old : 0;
        shmPut(g_cache[freeSlot].shm);
    }
    CacheEntry& e = g_cache[freeSlot];
    e.node = n; e.size = size; e.mtime = n->mtime; e.shm = s; e.lastUse = ++g_useClock;
    int k = 0; for (; path[k] && k < PATH_CAP - 1; ++k) e.path[k] = path[k]; e.path[k] = 0;
    shmRef(s);                                // одна ссылка - у кэша, вторая - вызывающему
    return s;
}

namespace {
// Записать байты только в уже прочитанные страницы: остальные потом прочтутся из файла,
// а он к этому времени уже новый.
void patchLoaded(Shm* s, u64 off, const char* data, u64 n) {
    Guard g(s->lk);
    ++s->gen;
    u64 done = 0;
    while (done < n) {
        u64 pos = off + done, in = pos & (PAGE - 1), idx = pos / PAGE;
        u64 k = PAGE - in < n - done ? PAGE - in : n - done;
        if (idx < s->cap && s->pages[idx]) memcpy(static_cast<u8*>(pmm::phys2virt(s->pages[idx])) + in, data + done, k);
        done += k;
    }
}
}

// Запись в файл - сквозь кэш. Раньше кэш просто выбрасывался, а окна, уже отображённые
// через mmap, видели старые страницы: bbolt в sing-box читал через mmap то, чего не писал,
// и считал базу испорченной ("page already freed"), VPN отваливался.
void fileCacheWrite(void* nodeP, u64 off, const char* data, u64 n) {
    fs::Node* nd = static_cast<fs::Node*>(nodeP);
    u64 size = fs::sizeOf(nd);
    Guard g(g_cacheLk);
    for (CacheEntry& e : g_cache) {
        if (!e.shm || e.node != nodeP) continue;
        if (size > e.shm->size) shmResize(e.shm, size);
        patchLoaded(e.shm, off, data, n);
        e.size = size;
        e.mtime = nd->mtime;
    }
}

// Новый размер файла (ftruncate): хвост за концом читается нулями, как в Linux.
void fileCacheResize(void* nodeP) {
    fs::Node* nd = static_cast<fs::Node*>(nodeP);
    u64 size = fs::sizeOf(nd);
    Guard g(g_cacheLk);
    for (CacheEntry& e : g_cache) {
        if (!e.shm || e.node != nodeP) continue;
        Shm* s = e.shm;
        u64 old = s->size;
        if (size < old) {
            Guard sg(s->lk);
            for (u64 pos = size; pos < old;) {
                u64 in = pos & (PAGE - 1), idx = pos / PAGE;
                u64 k = PAGE - in < old - pos ? PAGE - in : old - pos;
                if (idx < s->cap && s->pages[idx]) memset(static_cast<u8*>(pmm::phys2virt(s->pages[idx])) + in, 0, k);
                pos += k;
            }
        }
        shmResize(s, size);
        e.size = size;
        e.mtime = nd->mtime;
    }
}

void fileCacheDrop(void* nodeP) {
    Guard g(g_cacheLk);
    for (CacheEntry& e : g_cache)
        if (e.shm && e.node == nodeP) { shmPut(e.shm); e.shm = nullptr; }
}

i64 shmRead(Fd* f, char* data, u64 n) {
    u64 size = f->shm->size;
    if (f->off >= size) return 0;
    if (n > size - f->off) n = size - f->off;
    i64 r = copyShm(f->shm, f->off, data, n, false);
    if (r > 0) f->off += (u64)r;
    return r;
}

i64 shmWrite(Fd* f, const char* data, u64 n) {
    constexpr int O_APPEND = 0x400;
    if (f->flags & O_APPEND) f->off = f->shm->size;
    if (f->off + n > f->shm->size && !shmResize(f->shm, f->off + n)) return -E_NOMEM;
    i64 r = copyShm(f->shm, f->off, const_cast<char*>(data), n, true);
    if (r > 0) f->off += (u64)r;
    return r;
}

bool shmSyscall(Proc* p, u64 nr, const u64* a, i64& ret) {
    switch (nr) {
        case 319: {                                                   // memfd_create(name, flags)
            Fd* f = fdNew(FD_MEMFD);
            Shm* s = shmNew(0);
            if (!f || !s) { if (f) fdPut(f); if (s) shmPut(s); ret = -E_NOMEM; return true; }
            f->shm = s;
            f->flags = 2;                                             // O_RDWR
            char name[64] = "memfd:";
            strIn(p, name + 6, a[0], (int)sizeof(name) - 6);
            for (int i = 0; name[i] && i < PATH_CAP - 1; ++i) f->path[i] = name[i];
            ret = fdInstall(p, f, (a[1] & 1) != 0);                   // MFD_CLOEXEC
            if (ret < 0) fdPut(f);
            return true;
        }
        default: return false;
    }
}

u64 fileCacheBytes() { return __atomic_load_n(&g_filePages, __ATOMIC_ACQUIRE) * PAGE; }

// Как кэш страниц Linux: держим, пока память есть, а при нехватке отдаём файлы, которыми
// никто не пользуется, начиная с самых давних. Файлы открытых программ не трогаем.
u64 fileCacheTrim(u64 want) {
    u64 before = fileCacheBytes();
    for (;;) {
        u64 now = fileCacheBytes();
        if (before - now >= want) break;
        Shm* drop = nullptr;
        {
            Guard g(g_cacheLk);
            int i = oldestUnused();
            if (i < 0) break;
            drop = g_cache[i].shm;
            g_cache[i].shm = nullptr;
        }
        shmPut(drop);
    }
    return before - fileCacheBytes();
}

void memoryPressureCheck() {
    // Мало - это меньше восьмой части памяти (но не меньше 512 МБ): освобождаем до четверти.
    u64 total = pmm::totalBytes(), free = pmm::freeBytes();
    u64 low = total / 8 > (512ull << 20) ? total / 8 : (512ull << 20), high = total / 4;
    if (free >= low) return;
    u64 got = fileCacheTrim(high - free);
    if (got) klog::f("lx: памяти мало (свободно %llu МБ), отдал кэш файлов: %llu МБ\n", free >> 20, got >> 20);
}
}

