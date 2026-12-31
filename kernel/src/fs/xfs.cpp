// ЫвакОС - XFS (Red Hat, Fedora Server), только чтение, форматы v4 и v5.
#include "vol.hpp"
#include "rodisk.hpp"
#include "../lib/klog.hpp"

namespace yvak::vol {
namespace {
constexpr u16 T_MASK = 0xF000, T_DIR = 0x4000, T_REG = 0x8000, T_LNK = 0xA000;
constexpr u32 INC_FTYPE = 1, INC_KNOWN = 0xFF;
constexpr u64 LINK_BIT = 1ull << 63;
constexpr u64 DIR_DATA_END = 32ull << 30;           // дальше в каталоге идут только индексы

class Xfs final : public Volume {
public:
    RoDisk d;
    u32 bs = 0, agBlocks = 0, agCount = 0, inodeSize = 0, dirBlock = 0;
    u8 inoLog = 0, agLog = 0;
    bool v5 = false, ftype = false;
    u64 blocks = 0, freeB = 0, rootIno = 0;

    struct Ext { u64 off, block, len; bool empty; };
    struct Inode {
        u64 no = 0, size = 0;
        u16 mode = 0;
        u8 format = 0;
        u32 mtime = 0, forkLen = 0, nExt = 0;
        u8 fork[2048];
        Ext* ext = nullptr;
        u64 n = 0, cap = 0;
        ~Inode() { drop(); }
        void drop() { if (ext) heap::kfree(ext); ext = nullptr; n = cap = 0; no = 0; }
        bool add(const Ext& e) {
            if (n == cap) {
                u64 nc = cap ? cap * 2 : 16;
                Ext* x = static_cast<Ext*>(heap::kmalloc(nc * sizeof(Ext)));
                if (!x) return false;
                if (ext) { memcpy(x, ext, n * sizeof(Ext)); heap::kfree(ext); }
                ext = x; cap = nc;
            }
            ext[n++] = e;
            return true;
        }
    };
    Inode last_;

    bool init() {
        u8 s[512];
        if (!d.read(0, s, 512) || memcmp(s, "XFSB", 4)) return false;
        bs = be32(s + 4); blocks = be64(s + 8); rootIno = be64(s + 56);
        agBlocks = be32(s + 84); agCount = be32(s + 88);
        inodeSize = be16(s + 104); inoLog = s[123]; agLog = s[124];
        freeB = be64(s + 144);
        dirBlock = bs << s[192];
        int ver = be16(s + 100) & 15;
        v5 = ver == 5;
        if (ver < 4 || ver > 5 || bs < 512 || bs > 65536 || inodeSize < 256 || inodeSize > 2048 || agLog > 31 || inoLog > 8 || s[192] > 7 || dirBlock > 65536) return false;
        u32 inc = v5 ? be32(s + 216) : 0;
        if (inc & ~INC_KNOWN) { klog::f("xfs: раздел с неизвестными возможностями %x, не открываю\n", inc & ~INC_KNOWN); return false; }
        ftype = v5 ? (inc & INC_FTYPE) : (be32(s + 200) & 0x200);
        type = FS_XFS;
        clusterBytes = bs;
        int l = 0; while (l < 12 && s[108 + l]) ++l;
        copyName(label, s + 108, l, sizeof(label));
        Inode r;
        return load(rootIno, r) && (r.mode & T_MASK) == T_DIR;
    }

    u64 byteOf(u64 fsb) const { return ((fsb >> agLog) * agBlocks + (fsb & ((1ull << agLog) - 1))) * bs; }

    bool load(u64 no, Inode& o) {
        o.drop();
        u64 ag = no >> (agLog + inoLog), blk = (no >> inoLog) & ((1ull << agLog) - 1), idx = no & ((1u << inoLog) - 1);
        if (ag >= agCount) return false;
        u8 r[2048];
        if (!d.read((ag * agBlocks + blk) * bs + idx * inodeSize, r, inodeSize) || r[0] != 'I' || r[1] != 'N') return false;
        o.mode = be16(r + 2); o.format = r[5]; o.size = be64(r + 56);
        u32 core = r[4] >= 3 ? 176 : 100;
        u64 fl2 = r[4] >= 3 ? be64(r + 120) : 0;
        // Bigtime: наносекунды от декабря 1901 года одним числом.
        o.mtime = fromUnix(fl2 & 8 ? (i64)(be64(r + 40) / 1000000000ull) - 0x80000000ll : (i64)be32(r + 40));
        o.forkLen = r[82] ? r[82] * 8u : inodeSize - core;
        if (core + o.forkLen > inodeSize) return false;
        o.nExt = fl2 & 16 ? (u32)be64(r + 24) : be32(r + 76);
        memcpy(o.fork, r + core, o.forkLen);
        if (o.format == 2) {
            if (o.nExt * 16ull > o.forkLen) return false;
            for (u32 i = 0; i < o.nExt; ++i) if (!rec(o.fork + i * 16, o)) return false;
        } else if (o.format == 3) {
            u32 n = be16(o.fork + 2), max = (o.forkLen - 4) / 16;
            if (n > max) return false;
            for (u32 i = 0; i < n; ++i) if (!tree(be64(o.fork + 4 + max * 8 + i * 8), o, 0)) return false;
        } else if (o.format != 1) return false;
        o.no = no;
        return true;
    }

    static bool rec(const u8* p, Inode& o) {
        u64 a = be64(p), b = be64(p + 8);
        return o.add({ (a >> 9) & ((1ull << 54) - 1), ((a & 0x1FF) << 43) | (b >> 21), b & 0x1FFFFF, (a >> 63) != 0 });
    }

    bool tree(u64 fsb, Inode& o, int depth) {
        Buf b(bs);
        if (depth > 8 || !b || !d.read(byteOf(fsb), b.p, bs)) return false;
        bool good = !memcmp(b.p, "BMAP", 4) || !memcmp(b.p, "BMA3", 4);
        u32 lvl = be16(b.p + 4), n = be16(b.p + 6), head = v5 ? 72 : 24, max = (bs - head) / 16;
        if (!good || n > max) return false;
        for (u32 i = 0; i < n; ++i) {
            if (!lvl) { if (!rec(b.p + head + i * 16, o)) return false; }
            else if (!tree(be64(b.p + head + max * 8 + i * 8), o, depth + 1)) return false;
        }
        return true;
    }

    i64 content(const Inode& in, u64 off, void* buf, u64 len) {
        if (off >= in.size) return 0;
        if (len > in.size - off) len = in.size - off;
        u8* out = static_cast<u8*>(buf);
        if (in.format == 1) {
            if (in.size > in.forkLen) return -1;
            memcpy(out, in.fork + off, len);
            return (i64)len;
        }
        u64 lo = 0, hi = in.n;
        while (lo < hi) { u64 m = (lo + hi) / 2; if ((in.ext[m].off + in.ext[m].len) * bs <= off) lo = m + 1; else hi = m; }
        for (u64 left = len; left;) {
            u64 n = left;
            if (lo >= in.n) { memset(out, 0, n); break; }
            const Ext& e = in.ext[lo];
            u64 start = e.off * bs, end = (e.off + e.len) * bs;
            if (off < start) { if (n > start - off) n = start - off; memset(out, 0, n); }
            else {
                if (n > end - off) n = end - off;
                if (e.empty) memset(out, 0, n);
                else if (!d.read(byteOf(e.block) + (off - start), out, n)) return -1;
                if (off + n == end) ++lo;
            }
            off += n; out += n; left -= n;
        }
        return (i64)len;
    }

    template <typename F> bool dir(const Inode& in, F fn) {
        if ((in.mode & T_MASK) != T_DIR) return false;
        if (in.format == 1) {
            const u8* p = in.fork;
            u32 n = p[0] ? p[0] : p[1], w = p[1] ? 8 : 4, o = 2 + w;
            for (u32 i = 0; i < n; ++i) {
                if (o >= in.forkLen) return false;
                u32 nl = p[o], at = o + 3 + nl + (ftype ? 1 : 0);
                if (at + w > in.forkLen) return false;
                if (!fn(p + o + 3, (int)nl, w == 8 ? be64(p + at) : be32(p + at))) return true;
                o = at + w;
            }
            return true;
        }
        Buf b(dirBlock);
        if (!b) return false;
        u64 end = in.size < DIR_DATA_END ? in.size : DIR_DATA_END;
        for (u64 off = 0; off < end; off += dirBlock) {
            if (content(in, off, b.p, dirBlock) != (i64)dirBlock) return false;
            bool one = !memcmp(b.p, "XD2B", 4) || !memcmp(b.p, "XDB3", 4);
            if (!one && memcmp(b.p, "XD2D", 4) && memcmp(b.p, "XDD3", 4)) continue;     // дыра
            u32 o = v5 ? 64 : 16, stop = dirBlock;
            if (one) { u64 tail = 8 + (u64)be32(b.p + dirBlock - 8) * 8; if (tail > dirBlock) return false; stop -= (u32)tail; }
            while (o + 16 <= stop) {
                if (be16(b.p + o) == 0xFFFF) { u32 l = be16(b.p + o + 2); if (l < 8) return false; o += l; continue; }
                u32 nl = b.p[o + 8], l = (8 + 1 + nl + (ftype ? 1 : 0) + 2 + 7) & ~7u;
                if (o + l > stop) return false;
                if (!fn(b.p + o + 9, (int)nl, be64(b.p + o))) return true;
                o += l;
            }
        }
        return true;
    }

    // Родитель нужен для ".." в ссылках: в коротком каталоге он в заголовке, в длинном записью.
    u64 parentOf(const Inode& in) {
        if (in.format == 1) return in.fork[1] ? be64(in.fork + 2) : be32(in.fork + 2);
        u64 r = 0;
        dir(in, [&](const u8* n, int l, u64 no) { if (l == 2 && n[0] == '.' && n[1] == '.') { r = no; return false; } return true; });
        return r;
    }

    bool linkText(const Inode& in, char* out, u32 cap) {
        if (in.size >= cap) return false;
        if (in.format == 1 || !v5) { if (content(in, 0, out, in.size) != (i64)in.size) return false; }
        else {
            Buf b(bs);                              // в v5 перед текстом 56 байт заголовка
            if (!b || !in.n || in.size > bs - 56 || !d.read(byteOf(in.ext[0].block), b.p, bs)) return false;
            memcpy(out, b.p + 56, in.size);
        }
        out[in.size] = 0;
        return true;
    }

    u64 follow(u64 from, const char* path, int depth) {
        if (depth > 8 || path[0] == '/') return 0;
        u64 cur = from;
        while (*path) {
            while (*path == '/') ++path;
            if (!*path) break;
            int n = 0; while (path[n] && path[n] != '/') ++n;
            if (n != 1 || path[0] != '.') {
                Inode in;
                if (!load(cur, in)) return 0;
                u64 hit = 0;
                if (n == 2 && path[0] == '.' && path[1] == '.') hit = parentOf(in);
                else dir(in, [&](const u8* nm, int l, u64 no) { if (l == n && !memcmp(nm, path, (u64)n)) { hit = no; return false; } return true; });
                Inode t;
                if (!hit || !load(hit, t)) return 0;
                if ((t.mode & T_MASK) == T_LNK) {
                    char s[1024];
                    if (!linkText(t, s, sizeof(s)) || !(hit = follow(cur, s, depth + 1))) return 0;
                }
                cur = hit;
            }
            path += n;
        }
        return cur;
    }

    u64 rootLoc() override { return rootIno; }
    bool list(u64 loc, u64, EntryFn fn, void* ctx) override {
        Inode in;
        if (!load(loc, in)) return false;
        return dir(in, [&](const u8* nm, int l, u64 no) {
            if (nm[0] == '.' && (l == 1 || (l == 2 && nm[1] == '.'))) return true;
            Inode f;
            if (!load(no, f)) return true;
            Entry e{};
            copyName(e.name, nm, l, sizeof(e.name));
            u16 t = f.mode & T_MASK;
            e.loc = no;
            if (t == T_LNK) {
                char s[1024];
                u64 to = linkText(f, s, sizeof(s)) ? follow(loc, s, 0) : 0;
                Inode x;
                if (to && load(to, x) && (x.mode & T_MASK) == T_REG) { e.loc = to; e.size = x.size; e.mtime = x.mtime; e.hidden = nm[0] == '.'; return fn(ctx, e); }
                e.loc |= LINK_BIT;
            } else if (t != T_DIR && t != T_REG) return true;
            e.dir = t == T_DIR;
            e.hidden = nm[0] == '.';
            e.size = e.dir ? 0 : f.size;
            e.mtime = f.mtime;
            return fn(ctx, e);
        });
    }
    i64 read(u64 loc, u64, u64 off, void* buf, u64 len, Cursor*) override {
        u64 no = loc & ~LINK_BIT;
        if (last_.no != no && !load(no, last_)) return -1;
        if (loc & LINK_BIT) {
            char s[1024];
            if (!linkText(last_, s, sizeof(s)) || off >= last_.size) return 0;
            if (len > last_.size - off) len = last_.size - off;
            memcpy(buf, s + off, len);
            return (i64)len;
        }
        return content(last_, off, buf, len);
    }
    u64 totalBytes() override { return blocks * bs; }
    u64 freeBytes() override { return freeB * bs; }
};
}

Volume* openXfs(int dev, u64 first, u64 count) {
    Xfs* v = new Xfs();
    if (!v) return nullptr;
    v->d.dev = v->dev = dev; v->d.first = v->first = first; v->d.count = v->count = count;
    v->readOnlyMount = true;
    if (v->init()) return v;
    delete v;
    return nullptr;
}
}
