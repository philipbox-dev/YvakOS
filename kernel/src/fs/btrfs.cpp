// ЫвакОС - Btrfs, только чтение. Диск один (или зеркало): RAID0/5/6/10 не собираем.
//
// Открывается верхний уровень, подтома видны папками. Сжатие zlib, lzo и zstd.
#include "vol.hpp"
#include "rodisk.hpp"
#include "../lib/klog.hpp"
#include "../lib/lzo.hpp"
#include "../lib/zstd.hpp"
#include "../ui/inflate.hpp"

namespace yvak::vol {
namespace {
constexpr u8 K_INODE = 1, K_REF = 12, K_DIR = 96, K_EXTENT = 108, K_ROOT = 132, K_CHUNK = 228;
constexpr u64 FS_TREE = 5, TOP_DIR = 256;
constexpr u64 LINK_BIT = 1ull << 39, INO_MASK = LINK_BIT - 1;
constexpr int TREE_SHIFT = 40;
constexpr u32 MAX_EXTENT = 128 * 1024;

struct Key {
    u64 id = 0; u8 type = 0; u64 off = 0;
    static Key at(const u8* p) { return { le64(p), p[8], le64(p + 9) }; }
    int cmp(const Key& o) const {
        if (id != o.id) return id < o.id ? -1 : 1;
        if (type != o.type) return type < o.type ? -1 : 1;
        return off < o.off ? -1 : off > o.off ? 1 : 0;
    }
};

class Btrfs final : public Volume {
public:
    RoDisk d;
    struct Chunk { u64 log, len, phys; };
    Chunk* chunks = nullptr;
    int nchunks = 0, capChunks = 0;
    u64 devid = 0, total = 0, used = 0, rootTree = 0;
    u32 node = 0;
    bool raid = false;

    struct Root { u64 id = 0, at = 0; };
    Root roots[8];
    int nextRoot = 0;

    u8* ext = nullptr;              // последний распакованный кусок файла
    u64 extAt = ~0ull, extLen = 0;
    zstd::Decoder* zs = nullptr;

    ~Btrfs() override {
        if (chunks) heap::kfree(chunks);
        if (ext) heap::kfree(ext);
        if (zs) heap::kfree(zs);
    }

    bool addChunk(u64 log, const u8* c, u32 n) {
        if (n < 80) return false;
        u32 stripes = le16(c + 44);
        u64 type = le64(c + 24);
        if (type & (0x8 | 0x40 | 0x80 | 0x100)) { raid = true; return true; }
        for (u32 i = 0; i < stripes && 48 + (i + 1) * 32 <= n; ++i) {
            if (le64(c + 48 + i * 32) != devid) continue;
            if (nchunks == capChunks) {
                int nc = capChunks ? capChunks * 2 : 32;
                Chunk* x = static_cast<Chunk*>(heap::kmalloc((u64)nc * sizeof(Chunk)));
                if (!x) return false;
                if (chunks) { memcpy(x, chunks, (u64)nchunks * sizeof(Chunk)); heap::kfree(chunks); }
                chunks = x; capChunks = nc;
            }
            chunks[nchunks++] = { log, le64(c), le64(c + 48 + i * 32 + 8) };
            return true;
        }
        return true;
    }

    bool read(u64 log, void* out, u64 len) {
        for (int i = 0; i < nchunks; ++i) {
            const Chunk& c = chunks[i];
            if (log < c.log || log - c.log >= c.len) continue;
            return len <= c.len - (log - c.log) && d.read(c.phys + (log - c.log), out, len);
        }
        return false;
    }

    // Обойти записи дерева от from по порядку. fn(ключ, данные, длина) возвращает false,
    // чтобы остановиться. false - дерево не прочиталось.
    template <typename F> bool scan(u64 at, const Key& from, F& fn, bool& stop, int depth = 0) {
        if (depth > 8) return false;
        Buf b(node);
        if (!b || !read(at, b.p, node) || le64(b.p + 0x30) != at) return false;
        u32 n = le32(b.p + 0x60);
        const u8* it = b.p + 0x65;
        if (!b.p[0x64]) {
            if (0x65 + (u64)n * 25 > node) return false;
            for (u32 i = lower(it, n, 25, from); i < n && !stop; ++i) {
                u32 off = le32(it + i * 25 + 17), sz = le32(it + i * 25 + 21);
                if ((u64)off + sz + 0x65 > node) return false;
                if (!fn(Key::at(it + i * 25), b.p + 0x65 + off, sz)) stop = true;
            }
            return true;
        }
        if (0x65 + (u64)n * 33 > node) return false;
        u32 i = lower(it, n, 33, from);
        if (i == n || Key::at(it + i * 33).cmp(from) > 0) { if (i) --i; }
        for (; i < n && !stop; ++i) if (!scan(le64(it + i * 33 + 17), from, fn, stop, depth + 1)) return false;
        return true;
    }

    static u32 lower(const u8* it, u32 n, u32 step, const Key& k) {
        u32 lo = 0, hi = n;
        while (lo < hi) { u32 m = (lo + hi) / 2; if (Key::at(it + m * step).cmp(k) < 0) lo = m + 1; else hi = m; }
        return lo;
    }

    // Наибольший ключ не больше k.
    bool floorKey(u64 at, const Key& k, Key& out) {
        Buf b(node);
        for (int depth = 0; b && depth < 9; ++depth) {
            if (!read(at, b.p, node) || le64(b.p + 0x30) != at) return false;
            u32 n = le32(b.p + 0x60), step = b.p[0x64] ? 33 : 25;
            if (0x65 + (u64)n * step > node) return false;
            const u8* it = b.p + 0x65;
            u32 i = lower(it, n, step, k);
            if (i == n || Key::at(it + i * step).cmp(k) > 0) { if (!i) return false; --i; }
            if (!b.p[0x64]) { out = Key::at(it + i * step); return true; }
            at = le64(it + i * step + 17);
        }
        return false;
    }

    bool find(u64 tree, const Key& k, u8* out, u32 cap, u32& n) {
        bool ok = false, stop = false;
        auto fn = [&](const Key& x, const u8* p, u32 sz) {
            if (!x.cmp(k)) { n = sz < cap ? sz : cap; memcpy(out, p, n); ok = true; }
            return false;
        };
        return scan(tree, k, fn, stop) && ok;
    }

    u64 treeRoot(u64 id) {
        for (Root& r : roots) if (r.id == id && r.at) return r.at;
        u64 at = 0;
        bool stop = false;
        auto fn = [&](const Key& k, const u8* p, u32 n) {
            if (k.id != id || k.type != K_ROOT) return false;
            if (n >= 184) at = le64(p + 176);
            return true;                        // берём последнюю запись
        };
        if (!scan(rootTree, Key{ id, K_ROOT, 0 }, fn, stop) || !at) return 0;
        roots[nextRoot] = { id, at };
        nextRoot = (nextRoot + 1) % 8;
        return at;
    }

    bool init() {
        u8 s[4096];
        if (!d.read(0x10000, s, sizeof(s)) || memcmp(s + 0x40, "_BHRfS_M", 8)) return false;
        rootTree = le64(s + 0x50); total = le64(s + 0x70); used = le64(s + 0x78);
        node = le32(s + 0x94); devid = le64(s + 0xC9);
        if (node < 4096 || node > 65536 || (node & (node - 1))) return false;
        u32 n = le32(s + 0xA0);
        if (n > 2048) return false;
        for (u32 o = 0; o + 17 + 48 <= n;) {
            const u8* c = s + 0x32B + o;
            u32 len = 48 + le16(c + 17 + 44) * 32u;
            if (o + 17 + len > n || !addChunk(le64(c + 9), c + 17, len)) return false;
            o += 17 + len;
        }
        bool stop = false;
        int sys = nchunks;
        auto fn = [&](const Key& k, const u8* p, u32 sz) { return k.type != K_CHUNK || addChunk(k.off, p, sz); };
        if (!scan(le64(s + 0x58), Key{ 0, 0, 0 }, fn, stop) || stop) return false;
        (void)sys;                              // системные куски встретятся дважды, это не мешает
        if (raid) { klog::f("btrfs: раздел из нескольких дисков (RAID), такие не открываю\n"); return false; }
        type = FS_BTRFS;
        clusterBytes = le32(s + 0x90);
        int l = 0; while (l < 63 && s[0x12B + l]) ++l;
        copyName(label, s + 0x12B, l, sizeof(label));
        return treeRoot(FS_TREE) != 0;
    }

    struct Ino { u64 size = 0; u32 mode = 0, mtime = 0; };
    bool inode(u64 tree, u64 ino, Ino& o) {
        u8 b[160]; u32 n;
        if (!find(tree, Key{ ino, K_INODE, 0 }, b, sizeof(b), n) || n < 160) return false;
        o.size = le64(b + 16); o.mode = le32(b + 52); o.mtime = fromUnix((i64)le64(b + 136));
        return true;
    }

    struct Item { u64 tree = 0, ino = 0; u8 type = 0; const u8* name = nullptr; int len = 0; };
    template <typename F> bool dir(u64 treeId, u64 ino, F fn) {
        u64 at = treeRoot(treeId);
        if (!at) return false;
        bool stop = false;
        auto each = [&](const Key& k, const u8* p, u32 n) {
            if (k.id != ino || k.type != K_DIR) return false;
            if (n < 30 || 30u + le16(p + 27) > n) return true;
            Item e;
            Key to = Key::at(p);
            e.tree = to.type == K_ROOT ? to.id : treeId;
            e.ino = to.type == K_ROOT ? TOP_DIR : to.id;
            e.type = p[29]; e.name = p + 30; e.len = le16(p + 27);
            return fn(e);
        };
        return scan(at, Key{ ino, K_DIR, 0 }, each, stop);
    }

    u64 parentOf(u64 at, u64 ino) {
        u64 r = 0;
        bool stop = false;
        auto fn = [&](const Key& k, const u8*, u32) { if (k.id == ino && k.type == K_REF) r = k.off; return false; };
        scan(at, Key{ ino, K_REF, 0 }, fn, stop);
        return r;
    }

    // Куда ведёт ссылка в пределах раздела.
    bool follow(u64 tree, u64 from, const char* path, int depth, Item& out) {
        if (depth > 8 || path[0] == '/') return false;      // корень чужой системы нам неизвестен
        out = Item{ tree, from, 2 };
        while (*path) {
            while (*path == '/') ++path;
            if (!*path) break;
            int n = 0; while (path[n] && path[n] != '/') ++n;
            if (n == 2 && path[0] == '.' && path[1] == '.') {
                out.ino = parentOf(treeRoot(out.tree), out.ino);
                if (!out.ino) return false;
            } else if (n != 1 || path[0] != '.') {
                Item hit;
                dir(out.tree, out.ino, [&](const Item& e) {
                    if (e.len != n || memcmp(e.name, path, (u64)n)) return true;
                    hit = e;
                    return false;
                });
                if (!hit.ino) return false;
                if (hit.type == 7) {
                    char t[1024];
                    i64 k = content(hit.tree, hit.ino, ~0ull, 0, t, sizeof(t) - 1);
                    if (k <= 0) return false;
                    t[k] = 0;
                    if (!follow(out.tree, out.ino, t, depth + 1, hit)) return false;
                }
                out = hit;
            }
            path += n;
        }
        return true;
    }

    u64 rootLoc() override { return FS_TREE << TREE_SHIFT | TOP_DIR; }

    bool list(u64 loc, u64, EntryFn fn, void* ctx) override {
        u64 tree = loc >> TREE_SHIFT, ino = loc & INO_MASK;
        return dir(tree, ino, [&](const Item& e) {
            Item it = e;
            Entry x{};
            copyName(x.name, e.name, e.len, sizeof(x.name));
            if (it.type == 7) {
                char t[1024];
                i64 k = content(it.tree, it.ino, ~0ull, 0, t, sizeof(t) - 1);
                Item to;
                if (k > 0) { t[k] = 0; if (follow(tree, ino, t, 0, to) && to.type == 1) it = to; }
            } else if (it.type != 1 && it.type != 2) return true;
            Ino in;
            u64 at = treeRoot(it.tree);
            if (!at || !inode(at, it.ino, in)) return true;
            x.dir = it.type == 2;
            x.hidden = x.name[0] == '.';
            x.size = x.dir ? 0 : in.size;
            x.mtime = in.mtime;
            x.loc = it.tree << TREE_SHIFT | it.ino | (it.type == 7 ? LINK_BIT : 0);
            return fn(ctx, x);
        });
    }

    bool unpack(u8 how, const u8* s, u64 n, u8* out, u64 cap) {
        u64 got = 0;
        if (how == 1) { if (n < 3 || !inflate::run(s + 2, n - 2, out, cap, got)) return false; }
        else if (how == 2) {
            if (n < 4) return false;
            u64 end = le32(s), i = 4;
            if (end > n) return false;
            while (i + 4 <= end && got < cap) {
                if (4096 - (i & 4095) < 4) i = (i + 4095) & ~4095ull;   // длина не рвётся на стыке страниц
                if (i + 4 > end) break;
                u64 k = le32(s + i), w = 0;
                i += 4;
                if (k > end - i || !lzo::run(s + i, k, out + got, cap - got, w)) return false;
                i += k; got += w;
            }
        } else if (how == 3) {
            if (!zs) zs = static_cast<zstd::Decoder*>(heap::kmalloc(sizeof(zstd::Decoder)));
            if (!zs || !zs->run(s, n, out, cap, got)) return false;
        } else return false;
        memset(out + got, 0, cap - got);
        return true;
    }

    // Содержимое файла. size ~0 - длина неизвестна (ссылки), читаем, что есть.
    i64 content(u64 treeId, u64 ino, u64 size, u64 off, void* buf, u64 len) {
        u64 at = treeRoot(treeId);
        if (!at) return -1;
        if (size != ~0ull) {
            if (off >= size) return 0;
            if (len > size - off) len = size - off;
            memset(buf, 0, len);                            // дыры остаются нулями
        }
        u8* out = static_cast<u8*>(buf);
        u64 end = off + len, top = 0;
        bool bad = false, stop = false;
        Key from{ ino, K_EXTENT, off };
        Key f;
        if (floorKey(at, from, f) && f.id == ino && f.type == K_EXTENT) from = f;
        auto fn = [&](const Key& k, const u8* p, u32 n) {
            if (k.id != ino || k.type != K_EXTENT || k.off >= end) return false;
            if (n < 21) { bad = true; return false; }
            u64 ram = le64(p + 8), start = k.off;
            u8 how = p[16], kind = p[20];
            const u8* src = nullptr;
            u64 have, disk = 0, inner = 0;
            if (kind == 0) {
                have = ram;
                src = p + 21;
                if (how) {
                    if (ram > MAX_EXTENT || !room()) { bad = true; return false; }
                    extAt = ~0ull;
                    if (!unpack(how, p + 21, n - 21, ext, ram)) { bad = true; return false; }
                    src = ext;
                } else if (have > n - 21) have = n - 21;
            } else {
                if (n < 53) { bad = true; return false; }
                disk = le64(p + 21); inner = le64(p + 37); have = le64(p + 45);
                if (kind == 2) disk = 0;
            }
            u64 a = start > off ? start : off, b = start + have < end ? start + have : end;
            if (a >= b) return true;
            if (b - off > top) top = b - off;
            u8* o = out + (a - off);
            if (src) memcpy(o, src + (a - start), b - a);
            else if (!disk) memset(o, 0, b - a);
            else if (!how) { if (!read(disk + inner + (a - start), o, b - a)) { bad = true; return false; } }
            else {
                if (extAt != disk) {
                    u64 pn = le64(p + 29);
                    if (ram > MAX_EXTENT || pn > MAX_EXTENT * 2 || !room()) { bad = true; return false; }
                    Buf z(pn);
                    extAt = ~0ull;
                    if (!z || !read(disk, z.p, pn) || !unpack(how, z.p, pn, ext, ram)) { bad = true; return false; }
                    extAt = disk; extLen = ram;
                }
                if (inner + (b - start) > extLen) { bad = true; return false; }
                memcpy(o, ext + inner + (a - start), b - a);
            }
            return true;
        };
        if (!scan(at, from, fn, stop) || bad) return -1;
        return size == ~0ull ? (i64)top : (i64)len;
    }

    bool room() { if (!ext) ext = static_cast<u8*>(heap::kmalloc(MAX_EXTENT)); return ext; }

    i64 read(u64 loc, u64 fileSize, u64 off, void* buf, u64 len, Cursor*) override {
        return content(loc >> TREE_SHIFT, loc & INO_MASK, fileSize, off, buf, len);
    }
    u64 totalBytes() override { return total; }
    u64 freeBytes() override { return total > used ? total - used : 0; }
};
}

Volume* openBtrfs(int dev, u64 first, u64 count) {
    Btrfs* v = new Btrfs();
    if (!v) return nullptr;
    v->d.dev = v->dev = dev; v->d.first = v->first = first; v->d.count = v->count = count;
    v->readOnlyMount = true;
    if (v->init()) return v;
    delete v;
    return nullptr;
}
}
