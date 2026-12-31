// ЫвакОС - ext2, ext3 и ext4, только чтение.
//
// Умеем: экстенты и старые косвенные блоки, 64-битные группы, meta_bg, данные внутри inode,
// разреженные файлы. Журнал не проигрываем: если диск выдернули на ходу, последние секунды
// записи видны не будут, об этом пишем в dmesg.
#include "vol.hpp"
#include "rodisk.hpp"
#include "../lib/klog.hpp"

namespace yvak::vol {
namespace {
constexpr u32 IN_META_BG = 0x10, IN_64BIT = 0x80, IN_RECOVER = 0x4;
constexpr u32 IN_OK = 0x2 | 0x4 | 0x10 | 0x40 | 0x80 | 0x100 | 0x200 | 0x400 | 0x2000 | 0x4000 | 0x8000 | 0x10000 | 0x20000;
constexpr u32 FL_EXTENTS = 0x80000, FL_INLINE = 0x10000000, FL_ENCRYPT = 0x800;
constexpr u64 LINK_BIT = 1ull << 40;        // loc ссылки на папку: читаем текст самой ссылки
constexpr u16 T_MASK = 0xF000, T_DIR = 0x4000, T_REG = 0x8000, T_LNK = 0xA000;

class Ext4 final : public Volume {
public:
    RoDisk d;
    u32 bs = 0, inodeSize = 128, perGroupInodes = 0, perGroupBlocks = 0, firstData = 0, descSize = 32, incompat = 0;
    u64 blocks = 0, freeB = 0;
    u32 inodes = 0, metaBg = 0;

    struct Inode {
        u8 raw[1024];
        u16 mode() const { return le16(raw); }
        u32 flags() const { return le32(raw + 0x20); }
        u64 size() const { return le32(raw + 4) | ((mode() & T_MASK) == T_REG || (mode() & T_MASK) == T_DIR ? (u64)le32(raw + 0x6C) << 32 : 0); }
        const u8* block() const { return raw + 0x28; }
    };
    // Последний файл держим открытым: чтение идёт кусками, inode каждый раз тот же.
    Inode last_;
    u32 lastNo_ = 0;

    bool init() {
        u8 s[1024];
        if (!d.read(1024, s, 1024) || le16(s + 0x38) != 0xEF53) return false;
        u32 lg = le32(s + 0x18);
        if (lg > 6) return false;
        bs = 1024u << lg;
        inodes = le32(s); firstData = le32(s + 0x14);
        perGroupBlocks = le32(s + 0x20); perGroupInodes = le32(s + 0x28);
        incompat = le32(s + 0x4C) ? le32(s + 0x60) : 0;
        inodeSize = le32(s + 0x4C) ? le16(s + 0x58) : 128;
        blocks = le32(s + 4); freeB = le32(s + 0xC);
        if (incompat & IN_64BIT) {
            descSize = le16(s + 0xFE);
            blocks |= (u64)le32(s + 0x150) << 32; freeB |= (u64)le32(s + 0x158) << 32;
        }
        metaBg = le32(s + 0x104);
        if (!perGroupBlocks || !perGroupInodes || inodeSize < 128 || inodeSize > 1024 || (inodeSize & (inodeSize - 1)) || descSize < 32 || descSize > bs) return false;
        if (incompat & ~IN_OK) { klog::f("ext: раздел с неизвестными возможностями %x, не открываю\n", incompat & ~IN_OK); return false; }
        if (incompat & IN_RECOVER) klog::f("ext: раздел отключили на ходу, последние записи могут быть не видны\n");
        type = FS_EXT;
        clusterBytes = bs;
        copyName(label, s + 0x78, [&] { int n = 0; while (n < 16 && s[0x78 + n]) ++n; return n; }(), sizeof(label));
        Inode root;
        return inode(2, root) && (root.mode() & T_MASK) == T_DIR;
    }

    bool block(u64 b, u32 off, void* out, u32 n) { return b < blocks && d.read(b * bs + off, out, n); }

    bool inode(u32 no, Inode& out) {
        if (!no || no > inodes) return false;
        u32 g = (no - 1) / perGroupInodes, idx = (no - 1) % perGroupInodes;
        u32 perBlock = bs / descSize;
        u64 gb = g / perBlock;
        u64 where = (u64)firstData + 1 + gb;
        if ((incompat & IN_META_BG) && gb >= metaBg) {
            // Описания групп лежат в начале своей метагруппы. Если там есть копия
            // суперблока, они сдвинуты на один блок.
            u64 mg = gb * perBlock;
            where = (u64)firstData + mg * perGroupBlocks + (hasSuper(mg) ? 1 : 0);
        }
        u8 gd[64];
        if (!block(where, (g % perBlock) * descSize, gd, descSize < 64 ? descSize : 64)) return false;
        u64 table = le32(gd + 8) | (descSize >= 64 ? (u64)le32(gd + 0x28) << 32 : 0);
        memset(out.raw, 0, sizeof(out.raw));
        return d.read(table * bs + (u64)idx * inodeSize, out.raw, inodeSize);
    }

    static bool hasSuper(u64 g) {
        if (g <= 1) return true;
        constexpr u64 BASES[] = { 3, 5, 7 };
        for (u64 b : BASES) { u64 v = b; while (v < g) v *= b; if (v == g) return true; }
        return false;
    }

    // Физический блок для логического lb и сколько блоков дальше лежат подряд. phys 0 - дыра.
    bool map(const Inode& in, u64 lb, u64& phys, u64& run) {
        phys = 0; run = 1;
        if (in.flags() & FL_EXTENTS) return mapExtent(in, lb, phys, run);
        const u8* b = in.block();
        u64 per = bs / 4;
        if (lb < 12) {
            phys = le32(b + lb * 4);
            while (phys && lb + run < 12 && le32(b + (lb + run) * 4) == phys + run) ++run;
            return true;
        }
        lb -= 12;
        u64 span = 1;
        for (int lvl = 1; lvl <= 3; ++lvl) {
            u64 whole = span * per;
            if (lb < whole) {
                u64 at = le32(b + (11 + lvl) * 4);
                for (u64 s = span; at; s /= per) {
                    u64 i = lb / s; lb %= s;
                    u8 e[4];
                    if (!block(at, (u32)(i * 4), e, 4)) return false;
                    u64 next = le32(e);
                    if (s == 1) {
                        phys = next;
                        while (phys && i + run < per && run < 512) {
                            if (!block(at, (u32)((i + run) * 4), e, 4) || le32(e) != phys + run) break;
                            ++run;
                        }
                        return true;
                    }
                    at = next;
                }
                return true;            // дыра на уровне таблиц
            }
            lb -= whole;
            span = whole;
        }
        return false;
    }

    bool mapExtent(const Inode& in, u64 lb, u64& phys, u64& run) {
        Buf node(bs);
        if (!node) return false;
        memcpy(node.p, in.block(), 60);
        u32 cap = 60;
        for (int guard = 0; guard < 8; ++guard) {
            const u8* h = node.p;
            u32 n = le16(h + 2), depth = le16(h + 6);
            if (le16(h) != 0xF30A || 12 + n * 12 > cap) return false;
            if (!depth) {
                u64 next = ~0ull;
                for (u32 i = 0; i < n; ++i) {
                    const u8* e = h + 12 + i * 12;
                    u64 start = le32(e);
                    u32 len = le16(e + 4);
                    bool empty = len > 32768;        // место занято, но ещё не записано
                    if (empty) len -= 32768;
                    if (lb < start) { if (start < next) next = start; continue; }
                    if (lb >= start + len) continue;
                    run = start + len - lb;
                    phys = empty ? 0 : (((u64)le16(e + 6) << 32) | le32(e + 8)) + (lb - start);
                    return true;
                }
                phys = 0;
                run = next == ~0ull ? 1 : next - lb;
                return true;
            }
            int pick = -1;
            for (u32 i = 0; i < n; ++i) if (le32(h + 12 + i * 12) <= lb) pick = (int)i; else break;
            if (pick < 0) { phys = 0; run = 1; return true; }
            const u8* e = h + 12 + pick * 12;
            u64 child = le32(e + 4) | ((u64)le16(e + 8) << 32);
            if (!block(child, 0, node.p, bs)) return false;
            cap = bs;
        }
        return false;
    }

    // Хвост данных, лежащих внутри inode: расширенный атрибут system.data.
    const u8* inlineTail(const Inode& in, u32& n) {
        n = 0;
        if (inodeSize <= 128) return nullptr;
        u32 base = 128 + le16(in.raw + 0x80);
        if (base + 4 > inodeSize || le32(in.raw + base) != 0xEA020000) return nullptr;
        base += 4;
        for (u32 p = base; p + 16 <= inodeSize && le32(in.raw + p);) {
            const u8* e = in.raw + p;
            u32 nl = e[0], off = le16(e + 2), sz = le32(e + 8);
            if (e[1] == 7 && nl == 4 && p + 20 <= inodeSize && !memcmp(e + 16, "data", 4)) {
                if (sz > inodeSize || base + off + sz > inodeSize) return nullptr;
                n = sz;
                return in.raw + base + off;
            }
            p += (16 + nl + 3) & ~3u;
        }
        return nullptr;
    }

    i64 readInode(const Inode& in, u64 off, void* buf, u64 len) {
        u64 size = in.size();
        if (off >= size) return 0;
        if (len > size - off) len = size - off;
        u8* out = static_cast<u8*>(buf);
        if (in.flags() & FL_ENCRYPT) return -1;
        if (in.flags() & FL_INLINE) {
            u32 tn; const u8* tail = inlineTail(in, tn);
            for (u64 i = 0; i < len; ++i) {
                u64 at = off + i;
                out[i] = at < 60 ? in.block()[at] : at - 60 < tn ? tail[at - 60] : 0;
            }
            return (i64)len;
        }
        // Короткая ссылка хранит свой текст вместо номеров блоков.
        if ((in.mode() & T_MASK) == T_LNK && size < 60 && !(in.flags() & FL_EXTENTS)) { memcpy(out, in.block() + off, len); return (i64)len; }
        u64 left = len;
        while (left) {
            u64 lb = off / bs, in0 = off % bs, phys, run;
            if (!map(in, lb, phys, run)) return -1;
            u64 n = run * bs - in0;
            if (n > left || !run) n = left;
            if (!phys) memset(out, 0, n);
            else if (phys + run > blocks || !d.read(phys * bs + in0, out, n)) return -1;
            off += n; out += n; left -= n;
        }
        return (i64)len;
    }

    // Куда ведёт ссылка внутри раздела. 0 - никуда или наружу.
    u32 follow(u32 dirNo, const char* path, int depth) {
        if (depth > 8) return 0;
        u32 cur = path[0] == '/' ? 2 : dirNo;
        while (*path) {
            while (*path == '/') ++path;
            if (!*path) break;
            int n = 0; while (path[n] && path[n] != '/') ++n;
            Find f{ path, n, 0 };
            if (!walkDir(cur, &Ext4::findCb, &f) || !f.found) return 0;
            Inode in;
            if (!inode(f.found, in)) return 0;
            if ((in.mode() & T_MASK) == T_LNK) {
                char t[1024];
                u64 sz = in.size();
                if (sz >= sizeof(t) || readInode(in, 0, t, sz) != (i64)sz) return 0;
                t[sz] = 0;
                f.found = follow(cur, t, depth + 1);
                if (!f.found) return 0;
            }
            cur = f.found;
            path += n;
        }
        return cur;
    }

    struct Find { const char* name; int len; u32 found; };
    static bool findCb(void* c, const u8* name, int n, u32 no) {
        Find* f = static_cast<Find*>(c);
        if (n != f->len || memcmp(name, f->name, (u64)n)) return true;
        f->found = no;
        return false;
    }

    using DirFn = bool (*)(void* ctx, const u8* name, int n, u32 no);

    bool dirents(const u8* p, u32 n, DirFn fn, void* ctx, bool& stop) {
        for (u32 o = 0; o + 8 <= n;) {
            u32 no = le32(p + o), rl = le16(p + o + 4), nl = p[o + 6];
            if (rl == 0 || rl == 0xFFFF) rl = n - o;         // блок в 64 КиБ
            if (rl < 8 || (rl & 3) || o + rl > n) return false;
            if (no && nl && 8 + nl <= rl && !fn(ctx, p + o + 8, (int)nl, no)) { stop = true; return true; }
            o += rl;
        }
        return true;
    }

    bool walkDir(u32 no, DirFn fn, void* ctx) {
        Inode in;
        if (!inode(no, in) || (in.mode() & T_MASK) != T_DIR) return false;
        bool stop = false;
        if (in.flags() & FL_INLINE) {
            u32 tn; const u8* tail = inlineTail(in, tn);
            if (!fn(ctx, reinterpret_cast<const u8*>(".."), 2, le32(in.block()))) return true;
            if (!dirents(in.block() + 4, 56, fn, ctx, stop) || stop) return stop;
            return !tn || dirents(tail, tn, fn, ctx, stop);
        }
        Buf b(bs);
        if (!b) return false;
        for (u64 off = 0; off < in.size() && !stop; off += bs) {
            if (readInode(in, off, b.p, bs) != (i64)bs) return false;
            if (!dirents(b.p, bs, fn, ctx, stop)) { klog::f("ext: битый каталог, inode %u\n", no); return off > 0; }
        }
        return true;
    }

    struct ListCtx { Ext4* v; u32 dir; EntryFn fn; void* ctx; };
    static bool listCb(void* c, const u8* name, int n, u32 no) {
        ListCtx* x = static_cast<ListCtx*>(c);
        if (name[0] == '.' && (n == 1 || (n == 2 && name[1] == '.'))) return true;
        Inode in;
        if (!x->v->inode(no, in)) return true;
        Entry e{};
        copyName(e.name, name, n, sizeof(e.name));
        u16 t = in.mode() & T_MASK;
        e.loc = no;
        if (t == T_LNK) {
            char p[1024];
            u64 sz = in.size();
            if (sz >= sizeof(p) || x->v->readInode(in, 0, p, sz) != (i64)sz) return true;
            p[sz] = 0;
            u32 to = x->v->follow(x->dir, p, 0);
            Inode ti;
            // Файл открываем как обычный. Папку по ссылке внутрь не пускаем: она может
            // вести к своим же родителям, и обход дерева не закончится никогда.
            if (to && x->v->inode(to, ti) && (ti.mode() & T_MASK) == T_REG) { in = ti; e.loc = to; t = T_REG; }
            else e.loc |= LINK_BIT;
        } else if (t != T_DIR && t != T_REG) return true;       // устройства, сокеты
        e.dir = t == T_DIR;
        e.hidden = name[0] == '.' || (x->dir == 2 && !strcmp(e.name, "lost+found"));
        e.size = e.dir ? 0 : in.size();
        e.mtime = fromUnix(le32(in.raw + 0x10));
        return x->fn(x->ctx, e);
    }

    u64 rootLoc() override { return 2; }
    bool list(u64 loc, u64, EntryFn fn, void* ctx) override {
        ListCtx x{ this, (u32)loc, fn, ctx };
        return walkDir((u32)loc, listCb, &x);
    }
    i64 read(u64 loc, u64, u64 off, void* buf, u64 len, Cursor*) override {
        u32 no = (u32)loc;
        if (no != lastNo_) { lastNo_ = 0; if (!inode(no, last_)) return -1; lastNo_ = no; }
        return readInode(last_, off, buf, len);
    }
    u64 totalBytes() override { return blocks * bs; }
    u64 freeBytes() override { return freeB * bs; }
};
}

Volume* openExt(int dev, u64 first, u64 count) {
    Ext4* v = new Ext4();
    if (!v) return nullptr;
    v->d.dev = v->dev = dev; v->d.first = v->first = first; v->d.count = v->count = count;
    v->readOnlyMount = true;
    if (v->init()) return v;
    delete v;
    return nullptr;
}
}
