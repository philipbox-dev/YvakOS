// ЫвакОС - память процесса Linux: области (VMA), страницы по требованию, копирование
// между программой и ядром. Страницу заводим при первом обращении: программы резервируют
// гигабайты (JavaScriptCore - десятки), а трогают малую часть.
#include "internal.hpp"
#include "../mem/vmm.hpp"
#include "../mem/pmm.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include "../lib/new.hpp"

namespace yvak::lx {
namespace {
u64 pageDown(u64 v) { return v & ~(PAGE - 1); }
u64 pageUp(u64 v) { return (v + PAGE - 1) & ~(PAGE - 1); }

bool reserveVma(Mm* m, int want) {
    if (want <= m->capVma) return true;
    if (want > MAX_VMA) return false;
    int cap = m->capVma ? m->capVma : 64;
    while (cap < want) cap *= 2;
    Vma* v = static_cast<Vma*>(heap::kmalloc((u64)cap * sizeof(Vma)));
    if (!v) return false;
    memcpy(static_cast<void*>(v), m->vma, (u64)m->nvma * sizeof(Vma));
    if (m->vma) heap::kfree(m->vma);
    m->vma = v;
    m->capVma = cap;
    return true;
}

bool insertAt(Proc* p, int i, const Vma& v) {
    if (!reserveVma(p->mm, p->mm->nvma + 1)) return false;
    for (int k = p->mm->nvma; k > i; --k) p->mm->vma[k] = p->mm->vma[k - 1];
    p->mm->vma[i] = v;
    ++p->mm->nvma;
    return true;
}
void eraseAt(Proc* p, int i) {
    shmPut(p->mm->vma[i].shm);
    for (int k = i; k + 1 < p->mm->nvma; ++k) p->mm->vma[k] = p->mm->vma[k + 1];
    --p->mm->nvma;
}
// Разрезать область на границе a (если a внутри неё).
bool splitAt(Proc* p, u64 a) {
    int i = vmaFind(p, a);
    if (i < 0 || p->mm->vma[i].start == a) return true;
    Vma right = p->mm->vma[i];
    right.start = a;
    if (right.shm) { right.shmOff += a - p->mm->vma[i].start; shmRef(right.shm); }
    p->mm->vma[i].end = a;
    if (insertAt(p, i + 1, right)) return true;
    p->mm->vma[i].end = right.end;
    shmPut(right.shm);
    return false;
}
}

Mm* mmNew() {
    void* m = heap::kmalloc(sizeof(Mm));
    if (!m) return nullptr;
    Mm* mm = new (m) Mm();
    mm->cr3 = vmm::createSpace();
    if (!mm->cr3) { heap::kfree(m); return nullptr; }
    return mm;
}

Mm* mmClone(Mm* src) {
    Mm* d = mmNew();
    if (!d) return nullptr;
    MutexGuard g(src->lk);
    if (!reserveVma(d, src->nvma)) { mmPut(d); return nullptr; }
    for (int i = 0; i < src->nvma; ++i) { d->vma[i] = src->vma[i]; shmRef(d->vma[i].shm); }
    d->nvma = src->nvma;
    d->brkStart = src->brkStart; d->brkCur = src->brkCur; d->mmapTop = src->mmapTop;
    // Копируем только заведённые страницы: остальные появятся по требованию у каждого.
    for (int i = 0; i < src->nvma; ++i) {
        const Vma& v = src->vma[i];
        if (v.shm && !v.priv) continue;
        for (u64 a = vmm::nextMapped(src->cr3, v.start, v.end); a < v.end; a = vmm::nextMapped(src->cr3, a + PAGE, v.end)) {
            if (vmm::isSharedPage(src->cr3, a)) continue;   // общие страницы ребёнок возьмёт сам
            void* s = vmm::userPage(src->cr3, a);
            void* k = vmm::mapUserPageIn(d->cr3, a);
            if (!k) { mmPut(d); return nullptr; }
            memcpy(k, s, PAGE);
        }
    }
    return d;
}

void mmPut(Mm* m) {
    if (!m) return;
    if (__atomic_sub_fetch(&m->refs, 1, __ATOMIC_ACQ_REL) > 0) return;
    for (int i = 0; i < m->nvma; ++i) shmPut(m->vma[i].shm);
    vmm::freeSpace(m->cr3);
    if (m->vma) heap::kfree(m->vma);
    m->~Mm();
    heap::kfree(m);
}

int vmaFind(Proc* p, u64 addr) {
    int lo = 0, hi = p->mm->nvma - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (addr < p->mm->vma[m].start) hi = m - 1;
        else if (addr >= p->mm->vma[m].end) lo = m + 1;
        else return m;
    }
    return -1;
}

bool vmaAdd(Proc* p, u64 start, u64 end, u8 prot, u8 kind) {
    MutexGuard g_(p->mm->lk);
    if (end > USER_TOP) return false;
    start = pageDown(start); end = pageUp(end);
    if (end <= start) return false;
    int i = 0;
    while (i < p->mm->nvma && p->mm->vma[i].start < start) ++i;
    if (i > 0 && p->mm->vma[i - 1].end > start) return false;
    if (i < p->mm->nvma && p->mm->vma[i].start < end) return false;
    return insertAt(p, i, Vma{ start, end, prot, kind });
}

void vmaRemove(Proc* p, u64 start, u64 end) {
    MutexGuard g_(p->mm->lk);
    start = pageDown(start); end = pageUp(end);
    if (end <= start) return;
    splitAt(p, start);
    splitAt(p, end);
    for (int i = 0; i < p->mm->nvma;) {
        if (p->mm->vma[i].start >= start && p->mm->vma[i].end <= end) eraseAt(p, i);
        else ++i;
    }
    vmm::unmapUserRange(p->mm->cr3, start, end);
}

// madvise(MADV_DONTNEED). Раньше вызов ничего не делал, а аллокаторы (libpas в Bun,
// рантайм Go) считают такие страницы обнулёнными и выдают их снова как чистую память.
// Получали мусор и падали. Снимаем страницы: анонимные при обращении придут нулями,
// частное окно файла перечитается, общая память останется общей. Образ программы не
// трогаем: его страницы обратно из файла не подкачиваются.
void vmaDiscard(Proc* p, u64 start, u64 end) {
    MutexGuard g_(p->mm->lk);
    start = pageDown(start); end = pageUp(end);
    for (int i = 0; i < p->mm->nvma; ++i) {
        const Vma& v = p->mm->vma[i];
        if (v.end <= start || v.start >= end || v.kind == VK_IMAGE) continue;
        u64 s = v.start > start ? v.start : start;
        u64 e = v.end < end ? v.end : end;
        vmm::unmapUserRange(p->mm->cr3, s, e);
    }
}

bool vmaAddShared(Proc* p, u64 start, u64 end, u8 prot, Shm* s, u64 off, bool priv) {
    if (end > USER_TOP || end <= start) return false;
    MutexGuard g_(p->mm->lk);
    // Вид VK_ANON, а не VK_IMAGE: в /proc/self/maps образ подписан именем программы, и
    // окна библиотек под этим именем сбивали WebKit (падал в bmalloc при старте).
    if (!vmaAdd(p, start, end, prot, priv ? VK_ANON : VK_SHARED)) return false;
    int i = vmaFind(p, start);
    p->mm->vma[i].shm = s;
    p->mm->vma[i].shmOff = off;
    p->mm->vma[i].priv = priv;
    shmRef(s);
    return true;
}

bool vmaProtect(Proc* p, u64 start, u64 end, u8 prot) {
    MutexGuard g_(p->mm->lk);
    start = pageDown(start); end = pageUp(end);
    // Весь диапазон должен быть занят, иначе ENOMEM, как в Linux.
    for (u64 a = start; a < end;) {
        int i = vmaFind(p, a);
        if (i < 0) return false;
        a = p->mm->vma[i].end;
    }
    if (!splitAt(p, start) || !splitAt(p, end)) return false;
    for (int i = 0; i < p->mm->nvma; ++i) {
        Vma& v = p->mm->vma[i];
        if (v.start < start || v.end > end) continue;
        // Частное окно файла стало писаться: общие страницы снять, при обращении будет копия.
        if (v.priv && (prot & PR_WRITE) && !(v.prot & PR_WRITE)) vmm::unmapSharedRange(p->mm->cr3, v.start, v.end);
        v.prot = prot;
    }
    return true;
}

u64 vmaPick(Proc* p, u64 len) {
    MutexGuard g_(p->mm->lk);
    constexpr u64 LOW = 0x10000000;
    len = pageUp(len);
    u64 top = p->mm->mmapTop;
    for (int i = p->mm->nvma - 1; i >= 0; --i) {
        const Vma& v = p->mm->vma[i];
        if (v.start >= top) continue;
        if (v.end <= top && top - v.end >= len) return top - len;
        if (v.start < top) top = v.start;
    }
    return top >= LOW + len ? top - len : 0;
}

namespace {
// Сколько анонимных страниц завести с этой: память почти всегда трогают подряд. Одиночное
// касание берёт одну страницу, чтобы не раздувать редкие кучи JavaScriptCore.
int freshRun(Mm* mm, const Vma& v, u64 page) {
    constexpr u64 NEAR = 8;
    if (page < v.start + PAGE || !vmm::userPage(mm->cr3, page - PAGE)) return 1;
    u64 left = (v.end - page) / PAGE;
    u64 want = page >= v.start + NEAR * PAGE && vmm::userPage(mm->cr3, page - NEAR * PAGE) ? vmm::FRESH_MAX : NEAR;
    return (int)(left < want ? left : want);
}

// Страницу файла читаю до замка памяти: с флешки это миллисекунды, и раньше на них
// вставали все потоки программы, которым тоже понадобилась память.
void prefetchFile(Mm* mm, Proc* p, u64 addr) {
    Shm* s = nullptr;
    u64 index = 0;
    {
        MutexGuard g(mm->lk);
        int i = vmaFind(p, addr);
        if (i < 0 || !mm->vma[i].shm || vmm::userPage(mm->cr3, addr)) return;
        const Vma& v = mm->vma[i];
        s = v.shm;
        index = (v.shmOff + pageDown(addr) - v.start) / PAGE;
        shmRef(s);
    }
    shmPage(s, index);
    shmPut(s);
}
}

bool demandPage(Proc* p, u64 addr, bool write) {
    prefetchFile(p->mm, p, addr);
    MutexGuard g_(p->mm->lk);
    int i = vmaFind(p, addr);
    if (i < 0) return false;
    u8 prot = p->mm->vma[i].prot;
    if (!prot || (write && !(prot & PR_WRITE))) return false;
    const Vma& v = p->mm->vma[i];
    if (vmm::userPage(p->mm->cr3, addr)) {
        // Страница есть. Запись в общую страницу только на чтение: у частного окна -
        // своя копия (после mprotect на запись), у общего с записью - право записи.
        if (!write || !vmm::isSharedPage(p->mm->cr3, addr) || !v.shm) return true;
        u64 ph = shmPage(v.shm, (v.shmOff + pageDown(addr) - v.start) / PAGE);
        if (!ph) return false;
        if (!v.priv) return vmm::mapUserShared(p->mm->cr3, pageDown(addr), ph, true);
        void* k = vmm::mapUserPageIn(p->mm->cr3, pageDown(addr));
        if (!k) return false;
        memcpy(k, pmm::phys2virt(ph), PAGE);
        return true;
    }
    if (v.shm) {
        bool shareWrite = !v.priv && (prot & PR_WRITE);
        u64 ph = shmPage(v.shm, (v.shmOff + pageDown(addr) - v.start) / PAGE);
        if (!ph) return false;
        if (v.priv && (prot & PR_WRITE)) {
            // Частное окно с записью: своя копия страницы файла.
            void* k = vmm::mapUserPageIn(p->mm->cr3, pageDown(addr));
            if (!k) return false;
            memcpy(k, pmm::phys2virt(ph), PAGE);
            return true;
        }
        if (!vmm::mapUserShared(p->mm->cr3, pageDown(addr), ph, shareWrite)) return false;
        // Соседей из того же файла - сразу: подряд читают почти всегда (код библиотек).
        constexpr u64 AROUND = 16;
        for (u64 a = pageDown(addr) + PAGE, k = 1; k < AROUND && a < v.end; a += PAGE, ++k) {
            if (vmm::userPage(p->mm->cr3, a)) continue;
            u64 nph = shmPage(v.shm, (v.shmOff + a - v.start) / PAGE);
            if (!nph || !vmm::mapUserShared(p->mm->cr3, a, nph, shareWrite)) break;
        }
        return true;
    }
    return vmm::mapUserFresh(p->mm->cr3, pageDown(addr), freshRun(p->mm, v, pageDown(addr))) > 0;
}

bool touch(Proc* p, u64 va, u64 n, bool write) {
    if (!n) return true;
    if (va + n < va || va + n > (1ull << 47)) return false;
    for (u64 a = pageDown(va); a < va + n; a += PAGE)
        if (!demandPage(p, a, write)) return false;
    return true;
}

bool copyIn(Proc* p, void* dst, u64 va, u64 n) {
    if (!touch(p, va, n, false)) return false;
    memcpy(dst, reinterpret_cast<const void*>(va), n);
    return true;
}

bool copyOut(Proc* p, u64 va, const void* src, u64 n) {
    if (!touch(p, va, n, true)) return false;
    memcpy(reinterpret_cast<void*>(va), src, n);
    return true;
}

int strIn(Proc* p, char* dst, u64 va, int cap) {
    for (int i = 0; i < cap; ++i) {
        if ((i == 0 || ((va + i) & (PAGE - 1)) == 0) && !touch(p, va + i, 1, false)) return -1;
        char c = *reinterpret_cast<const char*>(va + i);
        dst[i] = c;
        if (!c) return i;
    }
    dst[cap - 1] = 0;
    return -1;
}

bool poke(Proc* p, u64 va, const void* src, u64 n) {
    MutexGuard g_(p->mm->lk);
    const u8* s = static_cast<const u8*>(src);
    while (n) {
        u64 page = pageDown(va), off = va - page;
        u8* k = static_cast<u8*>(vmm::userPage(p->mm->cr3, page));
        int i = vmaFind(p, page);
        const Vma* v = i >= 0 ? &p->mm->vma[i] : nullptr;
        // Частное окно файла: пишем в свою копию страницы, а не в кэш, общий на всех.
        if (v && v->shm && v->priv && (!k || vmm::isSharedPage(p->mm->cr3, page))) {
            u64 ph = shmPage(v->shm, (v->shmOff + page - v->start) / PAGE);
            k = ph ? static_cast<u8*>(vmm::mapUserPageIn(p->mm->cr3, page)) : nullptr;
            if (k) memcpy(k, pmm::phys2virt(ph), PAGE);
        } else if (!k) k = static_cast<u8*>(vmm::mapUserPageIn(p->mm->cr3, page));
        if (!k) return false;
        u64 take = PAGE - off < n ? PAGE - off : n;
        memcpy(k + off, s, take);
        s += take; va += take; n -= take;
    }
    return true;
}
}
