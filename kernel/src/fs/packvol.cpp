// ЫвакОС - сжатый корень Linux, формат описан в tools/packroot.py.
#include "packvol.hpp"
#include "../lib/klog.hpp"
#include "../lib/mutex.hpp"
#include "../lib/new.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include "../ui/image.hpp"
#include "../ui/deflate.hpp"
#include "../sched/sched.hpp"

namespace yvak::packvol {
namespace {
constexpr u32 HEADER = 64, NODE = 32, NAME_LIMIT = 255, FLAG_DIR = 1, SLOTS = 64;
constexpr int HELPERS = 3, QUEUE = 64;
constexpr u64 AHEAD = 8;             // кусков вперёд, когда файл читают подряд
constexpr u64 STORED = 1ull << 63;
// Курсор FAT через каждый мегабайт файла: прыжок назад начинается с ближайшей
// отметки, а не с первого кластера (файл в 350 МБ - это 85 тысяч кластеров).
constexpr u64 MARK = 1ull << 20;

struct Node {
    u32 nameOff;
    u16 nameLen, flags;
    u32 mtime, pad;
    u64 size, field;
};
static_assert(sizeof(Node) == NODE, "узел YLX - 32 байта");

u32 rd32(const u8* p) { return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
u64 rd64(const u8* p) { return rd32(p) | (u64)rd32(p + 4) << 32; }

class Pack : public vol::Volume {
public:
    vol::Volume* src = nullptr;
    u64 fileLoc = 0, fileSize = 0;
    vol::Cursor* marks = nullptr;
    u64 markCount = 0;
    u32 chunk = 0, nodeCount = 0, chunkCount = 0;
    u64 dataOff = 0, rawSize = 0;
    Node* nodes = nullptr;
    char* names = nullptr;
    u64* offs = nullptr;
    u32* crcs = nullptr;
    // Распакованные куски, вытесняется самый давний. Распаковка идёт без замка: раньше все
    // процессы браузера стояли в одной очереди за кусками, и ядра простаивали.
    enum State : u8 { EMPTY, LOADING, READY };
    struct Slot { u64 index = ~0ull; u8* data = nullptr; u64 used = 0, last = 0; int pins = 0; State state = EMPTY; };
    Slot slots[SLOTS];
    u64 tick = 0;
    Lock lk;                            // слоты и очередь помощников
    u64 queue[QUEUE];
    u32 qHead = 0, qLen = 0;
    int helpers[HELPERS];
    bool started = false;

    ~Pack() override {
        heap::kfree(nodes); heap::kfree(names); heap::kfree(offs); heap::kfree(crcs); heap::kfree(marks);
        for (Slot& s : slots) heap::kfree(s.data);
        delete src;
    }

    bool raw(u64 off, void* buf, u64 n) {
        vol::Cursor c;
        if (marks && off / MARK < markCount) c = marks[off / MARK];
        i64 r = src->read(fileLoc, fileSize, off, buf, n, &c);
        if (r != (i64)n) klog::f("корень Linux: раздел EFI отдал %lld из %llu байт с %llu\n", r, n, off);
        return r == (i64)n;
    }

    // Один проход по цепочке: курсор на начале каждого мегабайта.
    void placeMarks() {
        u64 count = (fileSize + MARK - 1) / MARK;
        marks = static_cast<vol::Cursor*>(heap::kmalloc(count * sizeof(vol::Cursor)));
        if (!marks) return;
        vol::Cursor c;
        u8 byte;
        for (u64 i = 0; i < count; ++i) {
            if (src->read(fileLoc, fileSize, i * MARK, &byte, 1, &c) != 1) break;
            marks[i] = c;
            markCount = i + 1;
        }
    }

    template <typename T> T* loadTable(u64 off, u64 bytes) {
        T* t = static_cast<T*>(heap::kmalloc(bytes ? bytes : 1));
        if (t && bytes && !raw(off, t, bytes)) { heap::kfree(t); return nullptr; }
        return t;
    }

    bool init() {
        u8 h[HEADER];
        if (fileSize < HEADER || !raw(0, h, HEADER) || memcmp(h, "YLX1", 4) || rd32(h + 4) != 2) return false;
        chunk = rd32(h + 8); nodeCount = rd32(h + 12); chunkCount = rd32(h + 16);
        u32 namesSize = rd32(h + 20);
        u64 nodesOff = rd64(h + 24), namesOff = rd64(h + 32), chunksOff = rd64(h + 40);
        dataOff = rd64(h + 48); rawSize = rd64(h + 56);
        if (!chunk || chunk > (1u << 20) || !nodeCount || dataOff > fileSize) return false;
        nodes = loadTable<Node>(nodesOff, (u64)nodeCount * NODE);
        names = loadTable<char>(namesOff, namesSize);
        offs = loadTable<u64>(chunksOff, ((u64)chunkCount + 1) * 8);
        crcs = loadTable<u32>(chunksOff + ((u64)chunkCount + 1) * 8, (u64)chunkCount * 4);
        if (!nodes || !names || !offs || !crcs) return false;
        for (u32 i = 0; i < nodeCount; ++i)
            if ((u64)nodes[i].nameOff + nodes[i].nameLen > namesSize) return false;
        placeMarks();
        type = vol::FS_UNKNOWN;
        memcpy(label, "linux", 6);
        clusterBytes = chunk;
        readOnlyMount = true;
        return true;
    }

    Slot* lookup(u64 index) {
        for (Slot& s : slots) if (s.state != EMPTY && s.index == index) return &s;
        return nullptr;
    }

    Slot* victim() {
        Slot* best = nullptr;
        for (Slot& s : slots) {
            if (s.state == LOADING || s.pins) continue;
            if (s.state == EMPTY) return &s;
            if (!best || s.last < best->last) best = &s;
        }
        return best;
    }

    // Кусок index распакованным и закреплённым (отпустить через unpin); nullptr - битый
    // образ или нет памяти. Если его уже распаковывает другой поток, ждём его.
    Slot* fetch(u64 index) {
        Slot* s;
        for (;;) {
            {
                Guard g(lk);
                s = lookup(index);
                if (s && s->state == READY) { ++s->pins; s->last = ++tick; return s; }
                if (!s && (s = victim())) {
                    s->state = LOADING; s->index = index; s->pins = 1;
                    break;
                }
            }
            sched::yield();
        }
        bool ok = load(*s);
        Guard g(lk);
        s->last = ++tick;
        s->state = ok ? READY : EMPTY;
        if (!ok) { s->pins = 0; s->index = ~0ull; }
        return ok ? s : nullptr;
    }

    void unpin(Slot* s) { Guard g(lk); --s->pins; }

    // Порченые байты (сбой чтения) ловит CRC: кусок читается ещё раз.
    bool load(Slot& s) {
        if (!s.data) s.data = static_cast<u8*>(heap::kmalloc(chunk));
        if (!s.data) { klog::f("корень Linux: нет памяти под кусок\n"); return false; }
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (!unpack(s.index, s.data, s.used)) return false;
            if (deflate::crc32(s.data, s.used) == crcs[s.index]) return true;
            klog::f("корень Linux: кусок %llu не сошёлся по CRC (попытка %d)\n", s.index, attempt + 1);
        }
        return false;
    }

    // ---- помощники: распаковывают то, что вот-вот понадобится ----
    void ask(u64 first, u64 end) {
        if (end > chunkCount) end = chunkCount;
        int added = 0;
        {
            Guard g(lk);
            for (u64 i = first; i < end && qLen < QUEUE; ++i) {
                if (lookup(i) || queued(i)) continue;
                queue[(qHead + qLen++) % QUEUE] = i;
                ++added;
            }
        }
        for (int i = 0; i < HELPERS && i < added; ++i) if (helpers[i] >= 0) sched::wake(helpers[i]);
    }

    bool queued(u64 index) const {
        for (u32 i = 0; i < qLen; ++i) if (queue[(qHead + i) % QUEUE] == index) return true;
        return false;
    }

    bool help() {
        u64 index;
        {
            Guard g(lk);
            if (!qLen) return false;
            index = queue[qHead];
            qHead = (qHead + 1) % QUEUE; --qLen;
            if (lookup(index)) return true;
        }
        if (Slot* s = fetch(index)) unpin(s);
        return true;
    }

    void startHelpers();

    bool unpack(u64 index, u8* out, u64& got) {
        u64 a = offs[index], b = offs[index + 1] & ~STORED;
        bool stored = a & STORED;
        a &= ~STORED;
        u64 want = index + 1 == chunkCount ? rawSize - index * chunk : chunk;
        if (b < a || b - a > chunk || want > chunk) return false;
        u64 n = b - a;
        if (stored) {
            if (n != want || !raw(dataOff + a, out, n)) return false;
            got = n;
            return true;
        }
        u8* packed = static_cast<u8*>(heap::kmalloc(n ? n : 1));
        bool ok = packed && raw(dataOff + a, packed, n) && ui::inflateRaw(packed, n, out, chunk, got) && got == want;
        heap::kfree(packed);
        if (!ok) klog::f("корень Linux: кусок %llu не распаковался\n", index);
        return ok;
    }

    u64 rootLoc() override { return 0; }

    bool list(u64 loc, u64, vol::EntryFn fn, void* ctx) override {
        if (loc >= nodeCount || !(nodes[loc].flags & FLAG_DIR)) return false;
        u64 first = nodes[loc].field & 0xFFFFFFFF, count = nodes[loc].field >> 32;
        if (first + count > nodeCount) return false;
        vol::Entry e;
        for (u64 i = first; i < first + count; ++i) {
            const Node& n = nodes[i];
            u32 l = n.nameLen < NAME_LIMIT ? n.nameLen : NAME_LIMIT;
            memcpy(e.name, names + n.nameOff, l);
            e.name[l] = 0;
            e.dir = n.flags & FLAG_DIR;
            e.hidden = false;
            e.size = n.size;
            e.mtime = vol::fromUnix(n.mtime);
            e.loc = i;
            e.slot = (u32)i;
            if (!fn(ctx, e)) break;
        }
        return true;
    }

    i64 read(u64 loc, u64, u64 off, void* buf, u64 len, vol::Cursor*) override {
        if (loc >= nodeCount || (nodes[loc].flags & FLAG_DIR)) return -1;
        const Node& n = nodes[loc];
        if (off >= n.size) return 0;
        if (len > n.size - off) len = n.size - off;
        if (n.field + n.size > rawSize) return -1;
        if (!len) return 0;
        u8* out = static_cast<u8*>(buf);
        u64 pos = n.field + off, done = 0;
        startHelpers();
        // Чтение длиннее куска - это поток файла (библиотека, шрифт): берём и дальше.
        u64 from = pos / chunk + 1, last = (pos + len - 1) / chunk, fileEnd = (n.field + n.size - 1) / chunk + 1;
        u64 till = len > chunk ? last + 1 + AHEAD : last + 1;
        ask(from, till < fileEnd ? till : fileEnd);
        while (done < len) {
            u64 index = pos / chunk, inside = pos % chunk;
            Slot* s = fetch(index);
            if (!s || inside >= s->used) {
                if (s) unpin(s);
                klog::f("корень Linux: кусок %llu не прочитан (узел %llu, смещение %llu)\n", index, loc, off + done);
                return done ? (i64)done : -1;
            }
            u64 k = s->used - inside;
            if (k > len - done) k = len - done;
            memcpy(out + done, s->data + inside, k);
            unpin(s);
            done += k; pos += k;
        }
        return (i64)done;
    }

    bool selfLocked() override { return true; }
    u64 totalBytes() override { return rawSize; }
    u64 freeBytes() override { return 0; }
};

Pack* g_served = nullptr;               // корень один на систему, его помощники живут всегда

[[noreturn]] void helperLoop() {
    for (;;) if (!g_served->help()) sched::nap(1000);
}

void Pack::startHelpers() {
    {
        Guard g(lk);
        if (started) return;
        started = true;
        for (int& h : helpers) h = -1;
        if (g_served) return;
        g_served = this;
    }
    for (int& h : helpers) {
        h = sched::create(helperLoop, 64 * 1024);
        if (h < 0) break;
        sched::setName(h, "Распаковка");
        sched::setAnyCpu(h);
    }
}
}

vol::Volume* open(vol::Volume* backing, u64 loc, u64 size) {
    Pack* p = new Pack;
    if (!p) return nullptr;
    p->src = backing;
    p->fileLoc = loc;
    p->fileSize = size;
    p->dev = backing->dev;
    if (!p->init()) { delete p; return nullptr; }
    klog::f("корень Linux: %u узлов, %llu МБ в %u кусках\n", p->nodeCount, p->rawSize >> 20, p->chunkCount);
    return p;
}
}
