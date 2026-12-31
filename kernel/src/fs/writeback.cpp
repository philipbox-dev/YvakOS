// ЫвакОС - отложенная запись (см. writeback.hpp).
//
// Том умеет заменить файл только целиком. Раньше программа Linux, дописывая строку в
// базу на 5 МБ, каждый раз отправляла на флешку все 5 МБ, и браузер стоял на своих
// кэшах. Теперь правки копятся в данных узла (Node::data, их и так читают все), а поток
// "Запись файлов" отправляет готовый файл на том, когда запись утихла.
#include "writeback.hpp"
#include "ext.hpp"
#include "../cpu/pit.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include "../sched/sched.hpp"

namespace yvak::fs {
using namespace yvak;
namespace {
constexpr int MAX_DIRTY = 256;
constexpr u64 QUIET_MS = 1000, CLOSED_MS = 200, MAX_AGE_MS = 3000, RETRY_MS = 10000, IDLE_MS = 30000;
constexpr u64 BYTES_PER_MS = 4096;          // большой файл пишем реже: не чаще его же времени записи
constexpr u64 PART = 512u << 10, KEEP_IN_NODE = 1u << 20;

// Всё под treeLock.
struct Dirty {
    Node* n = nullptr;
    u64 id = 0;              // отличает новую запись на месте старой
    u64 seq = 0, saved = 0;  // счётчик правок и сколько из них на диске
    u64 first = 0, last = 0, flushed = 0, notBefore = 0;
    bool soon = false;
    bool dirty() const { return n && seq != saved; }
};
Dirty g_d[MAX_DIRTY];
u64 g_id = 0;
Mutex g_flushLk;             // на том пишет кто-то один: иначе старый снимок лёг бы поверх нового

Dirty* findDirty(Node* n) {
    for (Dirty& d : g_d) if (d.n == n) return &d;
    return nullptr;
}

// Чистая запись большого файла больше не нужна: данные есть на диске, память отдаём.
void dropClean(Dirty& d) {
    Node* n = d.n;
    if (n->data && n->size > KEEP_IN_NODE) { heap::kfree(n->data); n->data = nullptr; n->size = n->cap = 0; }
    d = Dirty{};
}

Dirty* takeSlot(Node* n) {
    if (Dirty* d = findDirty(n)) return d;
    Dirty* best = nullptr;
    for (Dirty& d : g_d) {
        if (!d.n) { best = &d; break; }
        if (!d.dirty() && (!best || d.last < best->last)) best = &d;
    }
    if (!best) return nullptr;
    if (best->n) dropClean(*best);
    best->n = n; best->id = ++g_id;
    return best;
}

bool room(Node* f, u64 size) {
    if (f->data && size <= f->cap && !(f->flags & NF_BORROWED)) return true;
    u64 cap = size + size / 4 + 64;
    char* b = static_cast<char*>(heap::kmalloc(cap));
    if (!b) return false;
    if (f->data) {
        memcpy(b, f->data, f->size < size ? f->size : size);
        if (!(f->flags & NF_BORROWED)) heap::kfree(f->data);
    }
    f->flags &= (u8)~NF_BORROWED;
    f->data = b; f->cap = cap;
    return true;
}

void noteWrite(Node* f, Dirty* d) {
    if (d) {
        u64 now = pit::ticks();
        if (!d->dirty()) d->first = now;
        d->last = now; ++d->seq; d->soon = false;
    }
    touch(f);
}

bool writable(Node* f) { return f && !f->isDir && !readOnly(f) && !(f->flags & NF_VIRTUAL); }

// Место в таблице под файл на томе. Все заняты - сначала дописываем то, что есть.
bool prepare(Node* f, Dirty*& d) {
    d = nullptr;
    if (!(f->flags & NF_EXTERNAL)) return true;
    if (!f->data && sizeOf(f) && !load(f)) return false;
    d = takeSlot(f);
    return d != nullptr;
}

// Целиком под общим замком: пустой файл, мало памяти или том не умеет частями (FAT32).
bool wholeLocked(Node* f, Dirty& d) {
    Ext* e = f->ext;
    u64 loc = 0, seq = d.seq;
    vol::Dir dr = dirOf(f->parent);
    bool ok = e->v->writeFile(dr, e->slot, loc, f->data, f->size);
    keepDir(f->parent, dr);
    d.flushed = pit::ticks();
    if (ok) { e->loc = loc; e->size = f->size; e->cur = vol::Cursor{}; d.saved = seq; }
    else d.notBefore = d.flushed + RETRY_MS;
    return ok;
}
bool flushWhole(Node* want, u64 wantId) {
    MutexGuard fsLock_(treeLock());
    Dirty* d = findDirty(want);
    if (!d || d->id != wantId || !d->dirty()) return true;
    if (!want->ext || !want->ext->v || !want->parent || !want->parent->ext) { *d = Dirty{}; return false; }
    return wholeLocked(want, *d);
}

// Данные уже на томе: повесить их на запись в каталоге. Под treeLock.
bool hang(Node* f, Dirty& d, const BigWrite& b, u64 len, u64 seq, bool written) {
    d.flushed = pit::ticks();
    Node* p = f->parent;
    Ext* e = f->ext;
    bool ok = written && p && p->ext && e && e->v == b.v;
    if (ok) {
        vol::Dir dr = dirOf(p);
        ok = e->v->commit(dr, e->slot, b.loc, len);
        keepDir(p, dr);
    }
    if (!ok) { d.notBefore = d.flushed + RETRY_MS; return false; }
    e->loc = b.loc; e->size = len; e->cur = vol::Cursor{};
    d.saved = seq;
    if (d.dirty()) d.first = d.flushed;
    return true;
}

// Снимок файла на том. Место, данные и карта занятого места идут без treeLock, под ним только
// запись в каталоге: иначе рабочий стол ждал бы флешку. Куски небольшие: на время куска занят
// сам том, и чтение с него ждёт.
bool flushOne(Node* want, u64 wantId) {
    MutexGuard one(g_flushLk);
    BigWrite b;
    char* copy = nullptr;
    u64 len = 0, seq = 0;
    vol::Volume* local = nullptr;
    {
        MutexGuard fsLock_(treeLock());
        Dirty* d = findDirty(want);
        if (!d || d->id != wantId || !d->dirty()) return true;
        Node* p = want->parent;
        Ext* e = want->ext;
        if (!e || !e->v || !p || !p->ext) { *d = Dirty{}; return false; }
        len = want->size; seq = d->seq;
        copy = len ? static_cast<char*>(heap::kmalloc(len)) : nullptr;
        if (copy) memcpy(copy, want->data, len);
        if (copy && !e->v->remote()) local = e->v;           // место под файл займём уже без общего замка
        else if (!copy || !bigBegin(want, len, b)) {
            if (copy) heap::kfree(copy);
            return wholeLocked(want, *d);
        }
    }
    if (local) {
        if (local->reserve(len, b.loc)) { b.v = local; b.len = len; }
        else { heap::kfree(copy); return flushWhole(want, wantId); }
    }
    auto* v = static_cast<vol::Volume*>(b.v);
    const u64 part = v->clusterBytes > PART ? v->clusterBytes : PART;
    bool ok = true;
    for (u64 off = 0; off < len && ok; off += part) ok = bigPart(b, off, copy + off, len - off < part ? len - off : part);
    heap::kfree(copy);
    {
        MutexGuard fsLock_(treeLock());
        Dirty* d = findDirty(want);
        const bool ours = d && d->id == wantId;                  // нет - файл удалили или заменили
        if (ours) ok = hang(want, *d, b, len, seq, ok);
        if (ours && ok) b.v = nullptr;                           // место теперь у файла
        else if (!ours) ok = true;
    }
    if (b.v) bigAbort(b);
    v->settle();
    return ok;
}

bool due(const Dirty& d, u64 now) {
    if (!d.dirty() || now < d.notBefore) return false;
    u64 cost = d.n->size / BYTES_PER_MS;
    if (d.flushed && now - d.flushed < cost) return false;
    return now - d.last >= (d.soon ? CLOSED_MS : QUIET_MS) || now - d.first >= MAX_AGE_MS + cost;
}

// Следующий файл, которому пора; all - любой несохранённый. Заодно отпускает давно чистые.
bool pick(bool all, u64 before, Node*& n, u64& id) {
    MutexGuard fsLock_(treeLock());
    u64 now = pit::ticks();
    for (Dirty& d : g_d) {
        if (!d.n) continue;
        if (!all && !d.dirty() && now - d.last > IDLE_MS) { dropClean(d); continue; }
        if (all ? (d.dirty() && d.flushed < before) : due(d, now)) { n = d.n; id = d.id; return true; }
    }
    return false;
}

void report(bool ok) {
    static bool g_said = false;
    if (!ok && !g_said) klog::puts("фс: отложенная запись не удалась (диск полон или отключён), повторю\n");
    g_said = !ok;
}

[[noreturn]] void writebackThread() {
    for (;;) {
        Node* n; u64 id;
        if (pick(false, 0, n, id)) report(flushOne(n, id));
        else sched::nap(100);
    }
}
}  // namespace

bool writeAt(Node* f, u64 off, const char* data, u64 len) {
    MutexGuard fsLock_(treeLock());
    if (f && (f->flags & NF_VIRTUAL)) return write(f, data, len, true);
    if (!writable(f) || off + len < off) return false;
    Dirty* d;
    if (!prepare(f, d)) return false;
    if (!d || !d->dirty()) keepVersion(f);
    u64 old = f->size, end = off + len;
    if (!room(f, end > old ? end : old)) return false;
    if (off > old) memset(f->data + old, 0, off - old);
    memcpy(f->data + off, data, len);
    if (end > old) f->size = end;
    noteWrite(f, d);
    return true;
}

// Целый файл отложенной записью: данные видны сразу, на том уйдут потоком записи. Для
// настроек и состояния программ - их пишет цикл интерфейса, а флешка отвечает по 400 мс.
bool writeLater(const char* path, const char* data, u64 len) {
    MutexGuard fsLock_(treeLock());
    Node* f = resolve(path, nullptr);
    if (!f) f = writePath(path, "", 0);
    if (!f || f->isDir) return false;
    return writeLater(f, data, len);
}
bool writeLater(Node* f, const char* data, u64 len) {
    MutexGuard fsLock_(treeLock());
    if (!f || f->isDir) return false;
    if (!writeAt(f, 0, data, len) || !resize(f, len)) return write(f, data, len, false);
    flushSoon(f);
    return true;
}

bool resize(Node* f, u64 size) {
    MutexGuard fsLock_(treeLock());
    if (!writable(f)) return false;
    Dirty* d;
    if (!prepare(f, d)) return false;
    if (!d || !d->dirty()) keepVersion(f);
    if (!room(f, size)) return false;
    if (size > f->size) memset(f->data + f->size, 0, size - f->size);
    f->size = size;
    noteWrite(f, d);
    return true;
}

bool flushFile(Node* f) {
    u64 id;
    {
        MutexGuard fsLock_(treeLock());
        Dirty* d = findDirty(f);
        if (!f || !d || !d->dirty()) return true;
        id = d->id;
    }
    return flushOne(f, id);
}

void flushSoon(Node* f) {
    MutexGuard fsLock_(treeLock());
    Dirty* d = f ? findDirty(f) : nullptr;
    if (d) d->soon = true;
}

void flushWrites() {
    u64 start = pit::ticks() + 1;       // каждый файл один раз: сбойный не держит выключение
    Node* n; u64 id;
    while (pick(true, start, n, id)) {
        report(flushOne(n, id));
        while (pit::ticks() < start) sched::nap(1);
    }
    MutexGuard last(g_flushLk);         // поток записи мог ещё дописывать карту занятого места
}

void forgetWrites(Node* f) {
    MutexGuard fsLock_(treeLock());
    if (Dirty* d = f ? findDirty(f) : nullptr) *d = Dirty{};
}

void startWriteback() {
    int t = sched::create(writebackThread, 64 * 1024);
    if (t < 0) { klog::puts("фс: поток записи не создан\n"); return; }
    sched::setName(t, "Запись файлов");
    sched::setAnyCpu(t);
}
}
