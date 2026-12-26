// ЫвакОС - NTFS (диски Windows), только чтение.
//
// Умеем: файлы внутри записи MFT, раскиданные по диску, разреженные и сжатые (LZNT1),
// списки атрибутов у сильно раздробленных файлов, большие папки. Не умеем: шифрование EFS
// и сжатие системных файлов Windows 10 (WOF), такие файлы честно не открываются.
#include "vol.hpp"
#include "rodisk.hpp"
#include "lznt1.hpp"
#include "../lib/klog.hpp"

namespace yvak::vol {
namespace {
constexpr u32 AT_LIST = 0x20, AT_NAME = 0x60, AT_INFO = 0x70, AT_DATA = 0x80, AT_ROOT = 0x90, AT_ALLOC = 0xA0, AT_BITMAP = 0xB0, AT_REPARSE = 0xC0;
constexpr u64 REF_MASK = 0xFFFFFFFFFFFFull;
constexpr u64 HOLE = ~0ull;

struct Run { u64 vcn, lcn, len; };

// Содержимое одного атрибута: либо сразу байты, либо список кусков на диске.
struct Stream {
    bool ok = false, resident = false, compressed = false, encrypted = false;
    u8* bytes = nullptr;
    Run* runs = nullptr;
    int nruns = 0, cap = 0;
    u64 size = 0, valid = 0;
    u32 unit = 0;                   // кластеров в единице сжатия

    ~Stream() { clear(); }
    void clear() {
        if (bytes) heap::kfree(bytes);
        if (runs) heap::kfree(runs);
        bytes = nullptr; runs = nullptr; nruns = cap = 0; size = valid = 0; unit = 0;
        ok = resident = compressed = encrypted = false;
    }
    bool add(Run r) {
        if (nruns == cap) {
            int nc = cap ? cap * 2 : 16;
            Run* n = static_cast<Run*>(heap::kmalloc((u64)nc * sizeof(Run)));
            if (!n) return false;
            if (runs) { memcpy(n, runs, (u64)nruns * sizeof(Run)); heap::kfree(runs); }
            runs = n; cap = nc;
        }
        runs[nruns++] = r;
        return true;
    }
};

class Ntfs final : public Volume {
public:
    RoDisk d;
    u32 cl = 0, recSize = 0;
    u64 clusters = 0, freeCl = 0;
    Stream mft;
    bool counted = false;

    // Открытые файлы: чтение идёт кусками, список кусков каждый раз собирать дорого.
    struct Open { u64 ref = ~0ull, used = 0; Stream s; };
    Open open_[4];
    u64 tick = 0;
    u8* unitBuf = nullptr;
    u64 unitRef = ~0ull, unitIdx = 0;

    ~Ntfs() override { if (unitBuf) heap::kfree(unitBuf); }

    bool init() {
        u8 b[512];
        if (!d.read(0, b, 512) || memcmp(b + 3, "NTFS    ", 8)) return false;
        u32 bps = le16(b + 11), spc = b[13] > 0x80 ? 1u << (256 - b[13]) : b[13];
        cl = bps * spc;
        i8 cpr = (i8)b[0x40];
        recSize = cpr > 0 ? (u32)cpr * cl : 1u << -cpr;
        if (bps < 512 || bps > 4096 || !spc || cl > (2u << 20) || recSize < 512 || recSize > 65536) return false;
        clusters = le64(b + 0x28) / spc;
        u64 mftLcn = le64(b + 0x30);
        // Начало MFT известно из загрузочного сектора, остальное описано в её же записи 0.
        mft.ok = true;
        if (!mft.add({ 0, mftLcn, (u64)recSize * 16 / cl + 1 })) return false;
        mft.size = mft.valid = (u64)recSize * 16;
        Stream full;
        if (!stream(0, AT_DATA, nullptr, 0, full) || full.resident) return false;
        swapStreams(mft, full);
        type = FS_NTFS;
        clusterBytes = cl;
        Stream nm;
        if (stream(3, AT_NAME, nullptr, 0, nm) && nm.resident) utf16ToUtf8(nm.bytes, (int)(nm.size / 2), false, label, sizeof(label));
        return true;
    }

    static void swapStreams(Stream& a, Stream& b) {
        u8 t[sizeof(Stream)];
        memcpy(t, &a, sizeof(t)); memcpy(static_cast<void*>(&a), &b, sizeof(t)); memcpy(static_cast<void*>(&b), t, sizeof(t));
    }

    // Последние два байта каждого сектора записи хранятся отдельно, чтобы заметить
    // оборванную запись. Возвращаем их на место.
    static bool fixup(u8* r, u32 size) {
        u32 off = le16(r + 4), n = le16(r + 6);
        if (n < 2 || off + n * 2 > size || (n - 1) * 512 > size) return false;
        for (u32 i = 1; i < n; ++i) {
            u8* e = r + i * 512 - 2;
            if (e[0] != r[off] || e[1] != r[off + 1]) return false;
            e[0] = r[off + i * 2]; e[1] = r[off + i * 2 + 1];
        }
        return true;
    }

    bool record(u64 no, u8* out) {
        if (readStream(mft, ~0ull, no * recSize, out, recSize) != (i64)recSize) return false;
        return !memcmp(out, "FILE", 4) && fixup(out, recSize) && (le16(out + 0x16) & 1);
    }

    static bool nameIs(const u8* w, u32 n, const char* s, int len) {
        if ((int)n != len) return false;
        for (int i = 0; i < len; ++i) if (le16(w + i * 2) != (u8)s[i]) return false;
        return true;
    }

    // Обойти атрибуты записи. fn возвращает false, чтобы остановиться.
    template <typename F> void attrs(const u8* r, F fn) {
        for (u32 o = le16(r + 0x14); o + 16 <= recSize;) {
            const u8* a = r + o;
            u32 t = le32(a), len = le32(a + 4);
            if (t == 0xFFFFFFFF || len < 16 || o + len > recSize) return;
            if (!fn(a, t, len)) return;
            o += len;
        }
    }

    static bool parseRuns(const u8* a, u32 len, Stream& s) {
        u32 o = le16(a + 0x20);
        u64 vcn = le64(a + 0x10);
        i64 lcn = 0;
        while (o < len && a[o]) {
            u32 ln = a[o] & 15, on = a[o] >> 4;
            if (!ln || ln > 8 || on > 8 || o + 1 + ln + on > len) return false;
            u64 n = 0;
            for (u32 i = 0; i < ln; ++i) n |= (u64)a[o + 1 + i] << (i * 8);
            u64 at = HOLE;
            if (on) {
                u64 v = 0;
                for (u32 i = 0; i < on; ++i) v |= (u64)a[o + 1 + ln + i] << (i * 8);
                if (on < 8 && (a[o + ln + on] & 0x80)) v |= ~0ull << (on * 8);
                lcn += (i64)v;
                if (lcn < 0) return false;
                at = (u64)lcn;
            }
            if (!s.add({ vcn, at, n })) return false;
            vcn += n;
            o += 1 + ln + on;
        }
        return true;
    }

    bool take(const u8* a, u32 len, Stream& s) {
        u16 fl = le16(a + 12);
        if (!a[8]) {
            u32 n = le32(a + 16), off = le16(a + 20);
            if (off > len || n > len - off) return false;
            s.bytes = static_cast<u8*>(heap::kmalloc(n ? n : 1));
            if (!s.bytes) return false;
            memcpy(s.bytes, a + off, n);
            s.resident = s.ok = true;
            s.size = s.valid = n;
            return true;
        }
        if (len < 0x40) return false;
        if (le64(a + 0x10) == 0) {
            s.size = le64(a + 0x30); s.valid = le64(a + 0x38);
            s.compressed = fl & 0xFF; s.encrypted = fl & 0x4000;
            u32 cu = le16(a + 0x22);
            if (s.compressed) { if (cu > 8) return false; s.unit = cu ? 1u << cu : 16; }
            s.ok = true;
        }
        return parseRuns(a, len, s);
    }

    // Собрать атрибут целиком, при надобности из нескольких записей MFT.
    bool stream(u64 no, u32 want, const char* name, int nameLen, Stream& s) {
        Buf r(recSize);
        if (!r || !record(no, r.p)) return false;
        Stream list;
        bool bad = false;
        attrs(r.p, [&](const u8* a, u32 t, u32 len) {
            if (t == AT_LIST) { if (!take(a, len, list)) bad = true; return false; }
            return true;
        });
        if (bad) return false;
        if (!list.ok) {
            attrs(r.p, [&](const u8* a, u32 t, u32 len) {
                if (t != want || (u32)le16(a + 10) + a[9] * 2 > len || !nameIs(a + le16(a + 10), a[9], name, nameLen)) return true;
                if (!take(a, len, s)) bad = true;
                return false;
            });
            return s.ok && !bad;
        }
        if (list.size > (1u << 20)) return false;
        Buf l(list.size);
        if (!l || readStream(list, ~0ull, 0, l.p, list.size) != (i64)list.size) return false;
        Buf x(recSize);
        if (!x) return false;
        for (u64 o = 0; o + 26 <= list.size && !bad;) {
            const u8* e = l.p + o;
            u32 len = le16(e + 4);
            if (len < 26 || o + len > list.size) break;
            o += len;
            if (le32(e) != want || (u32)e[7] + e[6] * 2 > len || !nameIs(e + e[7], e[6], name, nameLen)) continue;
            u64 ref = le64(e + 16) & REF_MASK;
            u16 id = le16(e + 24);
            if (!record(ref, x.p)) return false;
            attrs(x.p, [&](const u8* a, u32 t, u32 alen) {
                if (t != want || le16(a + 14) != id) return true;
                if (!take(a, alen, s)) bad = true;
                return false;
            });
        }
        return s.ok && !bad;
    }

    static const Run* runAt(const Stream& s, u64 vcn) {
        int lo = 0, hi = s.nruns - 1;
        while (lo <= hi) {
            int m = (lo + hi) / 2;
            const Run& r = s.runs[m];
            if (vcn < r.vcn) hi = m - 1;
            else if (vcn >= r.vcn + r.len) lo = m + 1;
            else return &r;
        }
        return nullptr;
    }

    bool rawRead(const Stream& s, u64 off, u8* out, u64 len) {
        while (len) {
            const Run* r = runAt(s, off / cl);
            if (!r) return false;
            u64 in = off - r->vcn * cl, n = r->len * cl - in;
            if (n > len) n = len;
            if (r->lcn == HOLE) memset(out, 0, n);
            else if (!d.read(r->lcn * cl + in, out, n)) return false;
            off += n; out += n; len -= n;
        }
        return true;
    }

    // Одна единица сжатия (обычно 16 кластеров) распакованной в unitBuf.
    bool loadUnit(const Stream& s, u64 ref, u64 idx) {
        if (ref != ~0ull && unitRef == ref && unitIdx == idx) return true;
        u64 bytes = (u64)s.unit * cl;
        if (unitBuf) { heap::kfree(unitBuf); unitBuf = nullptr; }
        unitRef = ~0ull;
        unitBuf = static_cast<u8*>(heap::kmalloc(bytes));
        if (!unitBuf) return false;
        u64 start = idx * s.unit, have = 0;
        for (u64 c = 0; c < s.unit; ++c) {
            const Run* r = runAt(s, start + c);
            if (!r || r->lcn == HOLE) break;
            ++have;
        }
        if (!have) memset(unitBuf, 0, bytes);
        else if (have == s.unit) { if (!rawRead(s, start * cl, unitBuf, bytes)) return false; }
        else {
            Buf packed(have * cl);
            if (!packed || !rawRead(s, start * cl, packed.p, packed.n)) return false;
            if (!lznt1::unpack(packed.p, packed.n, unitBuf, bytes)) return false;
        }
        unitRef = ref; unitIdx = idx;
        return true;
    }

    i64 readStream(const Stream& s, u64 ref, u64 off, void* buf, u64 len) {
        if (off >= s.size) return 0;
        if (len > s.size - off) len = s.size - off;
        u8* out = static_cast<u8*>(buf);
        if (s.resident) { memcpy(out, s.bytes + off, len); return (i64)len; }
        if (s.encrypted) return -1;
        u64 done = 0;
        // Место выделено, но до конца не записано: дальше valid всегда нули.
        while (done < len) {
            u64 at = off + done, n = len - done;
            if (at >= s.valid) { memset(out + done, 0, n); break; }
            if (n > s.valid - at) n = s.valid - at;
            if (s.compressed) {
                u64 ub = (u64)s.unit * cl;
                if (!loadUnit(s, ref, at / ub)) return -1;
                u64 in = at % ub;
                if (n > ub - in) n = ub - in;
                memcpy(out + done, unitBuf + in, n);
            } else if (!rawRead(s, at, out + done, n)) return -1;
            done += n;
        }
        return (i64)len;
    }

    struct ListCtx { EntryFn fn; void* ctx; bool stop; };

    // Размер и дату в каталоге Windows обновляет не всегда (у жёстких ссылок почти никогда),
    // поэтому размер берём из самой записи файла.
    bool entry(const u8* e, u32 len, ListCtx& x) {
        if (len < 0x52) return true;
        const u8* k = e + 16;
        u64 ref = le64(e) & REF_MASK;
        u32 nl = k[0x40], fl = le32(k + 0x38);
        if (k[0x41] == 2 || ref < 16 || 0x42 + nl * 2 > len - 16) return true;   // короткое имя DOS, служебные файлы
        Entry o{};
        utf16ToUtf8(k + 0x42, (int)nl, false, o.name, sizeof(o.name));
        o.dir = fl & 0x10000000;
        o.hidden = (fl & 6) != 0;
        o.loc = ref;
        o.size = o.dir ? 0 : le64(k + 0x30);
        o.mtime = stamp(le64(k + 8));
        if (o.dir && (fl & 0x400)) return true;             // точка соединения: ведёт в другое место
        if (!o.dir) {
            Buf r(recSize);
            if (r && record(ref, r.p)) {
                attrs(r.p, [&](const u8* a, u32 t, u32 al) {
                    if (t == 0x10 && !a[8] && al >= le16(a + 20) + 16u) o.mtime = stamp(le64(a + le16(a + 20) + 8));
                    if (t != AT_DATA || a[9]) return t < AT_DATA || t == AT_DATA;
                    if (!a[8]) o.size = le32(a + 16);
                    else if (al >= 0x40 && !le64(a + 0x10)) o.size = le64(a + 0x30);
                    return false;
                });
            }
        }
        if (!x.fn(x.ctx, o)) { x.stop = true; return false; }
        return true;
    }

    static u32 stamp(u64 ft) {
        constexpr u64 SHIFT = 11644473600ull;       // от 1601 до 1970 года, секунд
        u64 s = ft / 10000000;
        return s > SHIFT && s - SHIFT < 0xFFFFFFFFull ? (u32)(s - SHIFT) : 0;
    }

    void entries(const u8* p, u32 n, ListCtx& x) {
        for (u32 o = 0; o + 16 <= n && !x.stop;) {
            u32 len = le16(p + o + 8);
            if (len < 16 || o + len > n || (le16(p + o + 12) & 2)) return;
            entry(p + o, len, x);
            o += len;
        }
    }

    u64 rootLoc() override { return 5; }
    bool list(u64 loc, u64, EntryFn fn, void* ctx) override {
        ListCtx x{ fn, ctx, false };
        Stream root;
        if (!stream(loc, AT_ROOT, "$I30", 4, root) || !root.resident || root.size < 32) return false;
        u32 block = le32(root.bytes + 8), off = 16 + le32(root.bytes + 16), used = le32(root.bytes + 20);
        if (off < root.size && 16 + (u64)used <= root.size && off <= 16 + used) entries(root.bytes + off, 16 + used - off, x);
        if (x.stop || !(root.bytes[28] & 1)) return true;
        Stream alloc, bits;
        if (!stream(loc, AT_ALLOC, "$I30", 4, alloc) || block < 512 || block > 65536) return false;
        bool haveBits = stream(loc, AT_BITMAP, "$I30", 4, bits);
        Buf b(block), m(haveBits ? bits.size : 0);
        if (!b || !m || (haveBits && readStream(bits, ~0ull, 0, m.p, bits.size) != (i64)bits.size)) return false;
        for (u64 i = 0; (i + 1) * block <= alloc.size && !x.stop; ++i) {
            if (haveBits && (i / 8 >= bits.size || !(m.p[i / 8] & (1 << (i & 7))))) continue;
            if (readStream(alloc, ~0ull, i * block, b.p, block) != (i64)block) return false;
            if (memcmp(b.p, "INDX", 4) || !fixup(b.p, block)) continue;
            u32 eo = 24 + le32(b.p + 24), eu = 24 + le32(b.p + 28);
            if (eo < eu && eu <= block) entries(b.p + eo, eu - eo, x);
        }
        return true;
    }

    i64 read(u64 loc, u64, u64 off, void* buf, u64 len, Cursor*) override {
        Open* o = &open_[0];
        for (Open& c : open_) { if (c.ref == loc) { o = &c; break; } if (c.used < o->used) o = &c; }
        if (o->ref != loc) {
            o->s.clear();
            o->ref = ~0ull;
            if (!stream(loc, AT_DATA, nullptr, 0, o->s)) return -1;
            o->ref = loc;
        }
        o->used = ++tick;
        return readStream(o->s, loc, off, buf, len);
    }
    u64 totalBytes() override { return clusters * cl; }
    u64 freeBytes() override {
        if (counted) return freeCl * cl;
        counted = true;
        Stream bm;
        if (!stream(6, AT_DATA, nullptr, 0, bm)) return 0;
        Buf b(1 << 20);
        if (!b) return 0;
        u64 busy = 0;
        for (u64 off = 0; off < bm.size; off += b.n) {
            i64 n = readStream(bm, ~0ull, off, b.p, b.n);
            if (n <= 0) return 0;
            for (i64 i = 0; i < n; ++i) for (u8 v = b.p[i]; v; v &= (u8)(v - 1)) ++busy;
        }
        freeCl = busy < clusters ? clusters - busy : 0;
        return freeCl * cl;
    }
};
}

Volume* openNtfs(int dev, u64 first, u64 count) {
    Ntfs* v = new Ntfs();
    if (!v) return nullptr;
    v->d.dev = v->dev = dev; v->d.first = v->first = first; v->d.count = v->count = count;
    v->readOnlyMount = true;
    if (v->init()) return v;
    delete v;
    return nullptr;
}
}
