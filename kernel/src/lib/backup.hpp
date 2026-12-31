// ЫвакОС - хранилище резервных копий. Без зависимостей от ядра (tests/test_backup.cpp).
//
// Файлы режутся на куски по содержимому, каждый кусок лежит в хранилище один раз, сколько бы
// копий на него ни ссылалось. Поэтому вторая копия занимает столько, сколько изменилось.
//
//   head.yvk        "YBACK1", номер хранилища, под паролем ли; ключ закрыт паролем
//   pNNNNNN.yvk     пачка кусков: таблица (SHA-256, размеры) и сами куски
//   sNNNNNNNNNN.yvk одна копия: дерево файлов и номера кусков, в имени время
//
// Порядок записи: сначала пачки, последней копия. Свет погас посередине - новой копии нет,
// прежние целы, а записанные пачки пригодятся в следующий раз. Готовые файлы не меняются.
#pragma once
#include "../ui/deflate.hpp"
#include "../ui/inflate.hpp"
#include "sealed.hpp"

namespace yvak::backup {
constexpr u32 MIN_PIECE = 256u << 10, MAX_PIECE = 4u << 20, PACK_FULL = 16u << 20;
constexpr u64 CUT_MASK = 0xFFFFFull << 40;                 // в среднем кусок около 1,2 МБ
constexpr u32 SEAL = 28;                                   // nonce 12 и метка 16, без пароля - начало SHA-256
constexpr u32 PACK_HEAD = 16, SNAP_HEAD = 24, MAX_NODES = 2000000;
constexpr u32 MAX_SNAP = 512u << 20;

inline void* grab(u64 n);                                  // память даёт тот, кто подключил
inline void drop(void* p);

template <typename T> struct Buf {
    T* d = nullptr; u64 n = 0, cap = 0;
    Buf() = default;
    ~Buf() { if (d) drop(d); }
    Buf(const Buf&) = delete;
    Buf& operator=(const Buf&) = delete;
    bool room(u64 want) {
        if (want <= cap) return true;
        u64 c = cap ? cap * 2 : 64;
        if (c < want) c = want;
        T* x = static_cast<T*>(grab(c * sizeof(T)));
        if (!x) return false;
        if (n) __builtin_memcpy(x, d, n * sizeof(T));
        if (d) drop(d);
        d = x; cap = c;
        return true;
    }
    bool add(const T* s, u64 k) { if (!room(n + k)) return false; if (k) __builtin_memcpy(d + n, s, k * sizeof(T)); n += k; return true; }
    bool push(const T& v) { T c = v; return add(&c, 1); }
    bool size(u64 k) { if (!room(k)) return false; if (k > n) __builtin_memset(d + n, 0, (k - n) * sizeof(T)); n = k; return true; }
    void clear() { n = 0; }
    void free() { if (d) drop(d); d = nullptr; n = cap = 0; }
    void swap(Buf& o) { T* a = d; u64 b = n, c = cap; d = o.d; n = o.n; cap = o.cap; o.d = a; o.n = b; o.cap = c; }
    T& operator[](u64 i) { return d[i]; }
    const T& operator[](u64 i) const { return d[i]; }
};
using Bytes = Buf<u8>;

struct Hash { u8 b[32]; };
inline bool same(const Hash& a, const Hash& b) { return !__builtin_memcmp(a.b, b.b, 32); }
inline Hash sha(const void* p, u64 n) {
    br_sha256_context c;
    Hash h;
    br_sha256_init(&c); br_sha256_update(&c, p, n); br_sha256_out(&c, h.b);
    return h;
}

// ---- где кончается кусок ----
struct Gear {
    u64 t[256] = {};
    constexpr Gear() {
        u64 x = 0x9E3779B97F4A7C15ull;
        for (u64& v : t) {
            x += 0x9E3779B97F4A7C15ull;
            u64 z = x;
            z = (z ^ z >> 30) * 0xBF58476D1CE4E5B9ull; z = (z ^ z >> 27) * 0x94D049BB133111EBull;
            v = z ^ z >> 31;
        }
    }
};
inline constexpr Gear GEAR{};
// n - сколько данных есть. Граница зависит только от содержимого рядом с ней, поэтому вставка
// в начало файла меняет один-два куска, а не все.
inline u64 cut(const u8* d, u64 n) {
    if (n <= MIN_PIECE) return n;
    u64 end = n < MAX_PIECE ? n : MAX_PIECE, h = 0;
    for (u64 i = MIN_PIECE - 64; i < end; ++i) {
        h = (h << 1) + GEAR.t[d[i]];
        if (i >= MIN_PIECE && !(h & CUT_MASK)) return i + 1;
    }
    return end;
}

// ---- какие копии оставить ----
struct Step { u32 age, every; };                           // моложе age секунд: по одной на every, 0 - все
// t - время копий от новых к старым. Старше последней ступени - не нужны; самая новая остаётся всегда.
inline void thin(const u32* t, int n, u32 now, const Step* s, int steps, bool* keep) {
    u32 slot = 0;
    int was = -1;
    for (int i = 0; i < n; ++i) {
        u32 age = now > t[i] ? now - t[i] : 0;
        int k = 0;
        while (k < steps && age >= s[k].age) ++k;
        if (k == steps) { keep[i] = i == 0; continue; }
        if (!s[k].every) { keep[i] = true; was = -1; continue; }
        u32 at = t[i] / s[k].every;
        keep[i] = i == 0 || k != was || at != slot;
        was = k; slot = at;
    }
}
constexpr u32 HOUR = 3600, DAY = 24 * HOUR;
inline constexpr Step COPIES[] = { { DAY, 0 }, { 30 * DAY, DAY }, { 365 * DAY, 7 * DAY }, { ~0u, 30 * DAY } };

// ---- дерево одной копии ----
struct Node {
    u32 parent, name, first, count;                        // дети подряд и всегда после родителя
    u64 size;
    u32 mtime, mode;
    u32 piece, pieces;
    static constexpr u32 DIR = 1u << 31, LOST = 1u << 30;  // LOST: файл не прочитался
    bool dir() const { return mode & DIR; }
};
static_assert(sizeof(Node) == 40);

struct Snap {
    u32 stamp = 0;
    Buf<Node> nodes;
    Buf<char> names;
    Buf<Hash> refs;
    const char* name(u32 i) const { return names.d + nodes[i].name; }
    void clear() { stamp = 0; nodes.clear(); names.clear(); refs.clear(); }
    // Ребёнок по имени, 0 - нет. from: с какого искать, порядок в папке обычно тот же.
    u32 child(u32 dir, const char* s, u32 from = 0) const {
        const Node& d = nodes[dir];
        for (u32 k = 0; k < d.count; ++k) {
            u32 i = d.first + (from + k) % d.count;
            const char *a = name(i), *b = s;
            while (*a && *a == *b) { ++a; ++b; }
            if (*a == *b) return i;
        }
        return 0;
    }
    u32 find(const char* path) const {                     // от корня копии, без начальной косой черты
        u32 at = 0;
        char part[256];
        while (*path) {
            int k = 0;
            while (*path && *path != '/') { if (k == 255) return 0; part[k++] = *path++; }
            part[k] = 0;
            if (*path) ++path;
            if (!k) continue;
            if (!nodes[at].dir() || !(at = child(at, part))) return 0;
        }
        return at;
    }
};

inline bool goodName(const char* s) {
    if (!*s || (s[0] == '.' && (!s[1] || (s[1] == '.' && !s[2])))) return false;
    u32 n = 0;
    for (; *s; ++s, ++n) if (*s == '/' || (u8)*s < 32) return false;
    return n < 256;
}
// Диск чужой: ни одному числу из файла не верим.
inline bool sane(const Snap& s) {
    u64 n = s.nodes.n;
    if (!n || n > MAX_NODES || !s.names.n || s.names[s.names.n - 1] || !s.nodes[0].dir()) return false;
    u64 next = 1;
    for (u64 i = 0; i < n; ++i) {
        const Node& a = s.nodes[i];
        if (a.name >= s.names.n || (i && !goodName(s.name((u32)i)))) return false;
        if (i && a.parent >= i) return false;
        if (a.dir()) {
            if (a.pieces) return false;
            if (!a.count) continue;
            if (a.first != next || a.count > n - next) return false;
            for (u64 k = next; k < next + a.count; ++k) if (s.nodes[k].parent != i) return false;
            next += a.count;
        } else if (a.count || a.piece > s.refs.n || a.pieces > s.refs.n - a.piece) return false;
    }
    return next == n;
}

// ---- куда пишем и откуда берём ----
struct Storage {
    virtual ~Storage() {}
    // Файл появляется под именем целиком или не появляется вовсе.
    virtual bool save(const char* name, const u8* d, u64 n) = 0;
    virtual i64 read(const char* name, u64 off, void* d, u64 n) = 0;
    virtual i64 size(const char* name) = 0;                // -1 - нет такого
    virtual bool remove(const char* name) = 0;
    virtual void list(void (*fn)(void* ctx, const char* name), void* ctx) = 0;
};
struct Source {
    virtual ~Source() {}
    virtual i64 read(u32 node, u64 off, void* d, u64 n) = 0;
};
using RandomFn = void (*)(void* p, u64 n);

struct Progress {
    volatile u64 done = 0, total = 0;                      // байты
    volatile u64 stored = 0;                               // столько нового легло на диск
    volatile u32 files = 0, lost = 0;
    volatile bool stop = false;
};
enum Result { OK, NONE, WRONG, BROKEN, NOMEM, NO_WRITE, STOPPED, NEED_PASS };

struct Piece { Hash h; u32 pack, off, raw, stored, flags; };
constexpr u32 F_DEFLATE = 1;

class Repo {
public:
    u8 id[16] = {};
    bool sealed_ = false;
    u8 key[32] = {};
    Buf<Piece> index;
    u32 packFull = PACK_FULL;

    Repo(Storage& s, RandomFn r) : st(s), rnd(r) {}
    ~Repo() { sealed::wipe(key, sizeof(key)); }

    // pass пустой - без пароля.
    Result create(const char* pass) {
        if (st.size("head.yvk") >= 0) return BROKEN;
        rnd(id, sizeof(id));
        sealed_ = pass && *pass;
        if (sealed_) rnd(key, sizeof(key));
        return saveHead(pass);
    }
    Result saveHead(const char* pass) {
        u8 h[32 + sealed::HEAD + 32] = { 'Y', 'B', 'A', 'C', 'K', '1' };
        __builtin_memcpy(h + 8, id, 16);
        h[24] = sealed_;
        u64 n = 32;
        if (sealed_) {
            sealed::Params p;
            rnd(p.salt, sizeof(p.salt));
            u8 k[32], nonce[12];
            if (!derive(pass, p, k)) return NOMEM;
            rnd(nonce, 12);
            __builtin_memcpy(h + 32 + sealed::HEAD, key, 32);
            sealed::seal(h + 32, 32, p, k, nonce);
            sealed::wipe(k, 32);
            n = sizeof(h);
        }
        return st.save("head.yvk", h, n) ? OK : NO_WRITE;
    }
    // Пароль или сразу ключ (сохранённый для копий по расписанию).
    Result open(const char* pass, const u8* ready = nullptr) {
        u8 h[32 + sealed::HEAD + 32];
        i64 n = st.read("head.yvk", 0, h, sizeof(h));
        if (n < 0) return NONE;
        if (n < 32 || __builtin_memcmp(h, "YBACK1\0\0", 8) || h[24] > 1) return BROKEN;
        __builtin_memcpy(id, h + 8, 16);
        sealed_ = h[24];
        if (!sealed_) return OK;
        if (n != sizeof(h)) return BROKEN;
        if (ready) { __builtin_memcpy(key, ready, 32); return OK; }
        if (!pass || !*pass) return NEED_PASS;
        sealed::Params p;
        u8 k[32];
        if (!sealed::readParams(h + 32, sealed::HEAD + 32, p)) return BROKEN;
        if (!derive(pass, p, k)) return NOMEM;
        bool ok = sealed::open(h + 32, sealed::HEAD + 32, k);
        sealed::wipe(k, 32);
        if (!ok) return WRONG;
        __builtin_memcpy(key, h + 32 + sealed::HEAD, 32);
        sealed::wipe(h, sizeof(h));
        return OK;
    }

    // Таблицы всех пачек. Недописанная или чужая пачка просто не участвует.
    Result loadIndex() {
        index.clear(); packs.clear(); lastPack = 0; badPacks = 0;
        st.list([](void* c, const char* s) { u32 n; if (number(s, 'p', n)) static_cast<Repo*>(c)->packs.push({ n, 0 }); }, this);
        for (u64 i = 0; i < packs.n; ++i) {
            if (packs[i].no > lastPack) lastPack = packs[i].no;
            if (!readTable(packs[i])) { packs[i].bad = true; ++badPacks; }
        }
        return rehash() ? OK : NOMEM;
    }
    const Piece* find(const Hash& h) const {
        if (!slots.n) return nullptr;
        for (u64 i = slotOf(h);; i = (i + 1) & (slots.n - 1)) {
            if (!slots[i]) return nullptr;
            if (same(index[slots[i] - 1].h, h)) return &index[slots[i] - 1];
        }
    }

    // next: дерево без кусков (имена, размеры, время). prev: прошлая копия или nullptr.
    // Остановили на полпути - прочитанное всё равно ложится на диск и в следующий раз пригодится.
    Result store(Snap& next, const Snap* prev, Source& src, Progress& p) {
        doneBase = 0;
        Result r = walk(next, prev, src, p);
        doneBase = 0;
        if (r != OK && r != STOPPED) { pack.clear(); table.clear(); loadIndex(); return r; }
        Result f = flush(p);
        return r != OK ? r : f != OK ? f : saveSnap(next);
    }
    Result walk(Snap& next, const Snap* prev, Source& src, Progress& p) {
        Bytes buf;
        Buf<u32> old;
        if (!buf.room(2 * (u64)MAX_PIECE) || !old.size(next.nodes.n)) return NOMEM;
        pack.clear(); table.clear();
        next.refs.clear();
        for (u64 i = 0; i < next.nodes.n; ++i) if (!next.nodes[i].dir()) p.total = p.total + next.nodes[i].size;
        u32 lastDir = ~0u, from = 0;
        for (u32 i = 0; i < next.nodes.n; ++i) {
            Node& a = next.nodes[i];
            a.piece = (u32)next.refs.n; a.pieces = 0;
            if (p.stop) return STOPPED;
            if (i && prev && (a.parent == 0 || old[a.parent])) {
                if (a.parent != lastDir) { lastDir = a.parent; from = 0; }
                u32 od = old[a.parent], k = prev->child(od, next.name(i), from);
                old[i] = k;
                if (k) from = k - prev->nodes[od].first + 1;
            }
            if (a.dir()) continue;
            const u64 want = a.size;
            if (old[i] && unchanged(a, prev->nodes[old[i]], *prev)) {
                const Node& o = prev->nodes[old[i]];
                if (!next.refs.add(prev->refs.d + o.piece, o.pieces)) return NOMEM;
                a.pieces = o.pieces;
            } else if (Result r = file(next, i, src, buf, p); r != OK) return r;
            p.files = p.files + 1;
            doneBase += want; p.done = doneBase;
        }
        return OK;
    }

    Result saveSnap(const Snap& s) {
        Bytes raw, out;
        u32 cnt[4] = { (u32)s.nodes.n, (u32)s.names.n, (u32)s.refs.n, 0 };
        u64 n = 16 + s.nodes.n * sizeof(Node) + s.names.n + s.refs.n * 32;
        if (n > MAX_SNAP || !raw.room(n)) return NOMEM;
        raw.add(reinterpret_cast<u8*>(cnt), 16);
        raw.add(reinterpret_cast<const u8*>(s.nodes.d), s.nodes.n * sizeof(Node));
        raw.add(reinterpret_cast<const u8*>(s.names.d), s.names.n);
        raw.add(reinterpret_cast<const u8*>(s.refs.d), s.refs.n * 32);
        if (!out.size(SNAP_HEAD + 12 + n + 16)) return NOMEM;
        u8* body = out.d + SNAP_HEAD + 12;
        u64 z = squeeze(raw.d, n, body);
        if (z == ~0ull) return NOMEM;
        u32 flags = z ? F_DEFLATE : 0;
        if (!z) { __builtin_memcpy(body, raw.d, n); z = n; }
        __builtin_memcpy(out.d, "YSNAP1\0\0", 8);
        __builtin_memcpy(out.d + 8, &s.stamp, 4);
        __builtin_memcpy(out.d + 12, &flags, 4);
        __builtin_memcpy(out.d + 16, &n, 8);
        close(out.d + SNAP_HEAD, z, out.d, SNAP_HEAD);
        char nm[24];
        fileName(nm, 's', s.stamp, 10);
        return st.save(nm, out.d, SNAP_HEAD + SEAL + z) ? OK : NO_WRITE;
    }
    Result loadSnap(u32 stamp, Snap& s) {
        char nm[24];
        fileName(nm, 's', stamp, 10);
        i64 size = st.size(nm);
        s.clear();
        if (size < 0) return NONE;
        Bytes f, raw;
        if (size < (i64)(SNAP_HEAD + SEAL) || size > (i64)MAX_SNAP) return BROKEN;
        if (!f.size((u64)size)) return NOMEM;
        if (st.read(nm, 0, f.d, (u64)size) != size) return BROKEN;
        u32 flags, st2; u64 n, z = (u64)size - SNAP_HEAD - SEAL;
        __builtin_memcpy(&st2, f.d + 8, 4);
        __builtin_memcpy(&flags, f.d + 12, 4);
        __builtin_memcpy(&n, f.d + 16, 8);
        if (__builtin_memcmp(f.d, "YSNAP1\0\0", 8) || st2 != stamp || n > MAX_SNAP || n < 16) return BROKEN;
        if (!unseal(f.d + SNAP_HEAD, z, f.d, SNAP_HEAD)) return BROKEN;
        const u8* b = f.d + SNAP_HEAD + 12;
        if (flags & F_DEFLATE) {
            u64 got = 0;
            if (!raw.size(n)) return NOMEM;
            if (!inflate::run(b, z, raw.d, n, got) || got != n) return BROKEN;
            b = raw.d;
        } else if (z != n) return BROKEN;
        u32 c[4];
        __builtin_memcpy(c, b, 16);
        if (c[0] > MAX_NODES || 16 + (u64)c[0] * sizeof(Node) + c[1] + (u64)c[2] * 32 != n) return BROKEN;
        b += 16;
        if (!s.nodes.size(c[0]) || !s.names.size(c[1]) || !s.refs.size(c[2])) return NOMEM;
        __builtin_memcpy(s.nodes.d, b, c[0] * sizeof(Node)); b += c[0] * sizeof(Node);
        __builtin_memcpy(s.names.d, b, c[1]); b += c[1];
        if (c[2]) __builtin_memcpy(s.refs.d, b, (u64)c[2] * 32);
        s.stamp = stamp;
        return sane(s) ? OK : BROKEN;
    }
    // От новых к старым.
    bool snaps(Buf<u32>& out) {
        out.clear();
        st.list([](void* c, const char* s) { u32 n; if (number(s, 's', n)) static_cast<Buf<u32>*>(c)->push(n); }, &out);
        for (u64 i = 1; i < out.n; ++i) for (u64 k = i; k && out[k] > out[k - 1]; --k) { u32 t = out[k]; out[k] = out[k - 1]; out[k - 1] = t; }
        return true;
    }
    bool removeSnap(u32 stamp) { char nm[24]; fileName(nm, 's', stamp, 10); return st.remove(nm); }

    // Кусок целиком, сверенный с его SHA-256. out - не меньше raw байт.
    Result piece(const Piece& p, u8* out) {
        Bytes f;
        u64 full = p.stored + (sealed_ ? SEAL : 0);
        char nm[24];
        fileName(nm, 'p', p.pack, 6);
        if (!f.size(full)) return NOMEM;
        if (st.read(nm, p.off, f.d, full) != (i64)full) return BROKEN;
        u8* b = f.d;
        if (sealed_) { if (!unseal(f.d, p.stored, nullptr, 0)) return BROKEN; b += 12; }
        if (p.flags & F_DEFLATE) {
            u64 got = 0;
            if (!inflate::run(b, p.stored, out, p.raw, got) || got != p.raw) return BROKEN;
        } else {
            if (p.stored != p.raw) return BROKEN;
            __builtin_memcpy(out, b, p.raw);
        }
        return same(sha(out, p.raw), p.h) ? OK : BROKEN;
    }
    // Чтение файла из копии с любого места. -1 - кусок потерян или испорчен.
    i64 read(const Snap& s, u32 node, u64 off, void* to, u64 n) {
        const Node& a = s.nodes[node];
        if (off >= a.size) return 0;
        if (n > a.size - off) n = a.size - off;
        if (curStamp != s.stamp || curNode != node || off < curAt) { curStamp = s.stamp; curNode = node; curK = 0; curAt = 0; }
        u8* o = static_cast<u8*>(to);
        u64 left = n;
        while (left) {
            if (curK >= a.pieces) return -1;
            const Hash& h = s.refs[a.piece + curK];
            const Piece* p = find(h);
            if (!p) return -1;
            if (off >= curAt + p->raw) { curAt += p->raw; ++curK; continue; }
            if (!haveCache || !same(cacheHash, h)) {
                haveCache = false;
                if (!cache.room(MAX_PIECE) || piece(*p, cache.d) != OK) return -1;
                cacheHash = h; haveCache = true;
            }
            u64 in = off - curAt, k = p->raw - in < left ? p->raw - in : left;
            __builtin_memcpy(o, cache.d + in, k);
            o += k; off += k; left -= k;
        }
        return (i64)n;
    }
    // Все ли куски копии на месте и целы. bad - сколько файлов пострадало.
    Result verify(const Snap& s, Progress& p, u32& bad) {
        Bytes out;
        Buf<u8> seen;                                      // 1 цел, 2 испорчен
        if (!out.room(MAX_PIECE) || !seen.size(index.n)) return NOMEM;
        bad = 0;
        for (u64 i = 0; i < s.nodes.n; ++i) if (!s.nodes[i].dir()) p.total = p.total + s.nodes[i].size;
        for (u64 i = 0; i < s.nodes.n; ++i) {
            const Node& a = s.nodes[i];
            if (a.dir()) continue;
            bool ok = true;
            u64 sum = 0;
            for (u32 k = 0; k < a.pieces; ++k) {
                if (p.stop) return STOPPED;
                const Piece* x = find(s.refs[a.piece + k]);
                if (!x) { ok = false; continue; }
                u8& v = seen[(u64)(x - index.d)];
                if (!v) v = piece(*x, out.d) == OK ? 1 : 2;
                ok = ok && v == 1;
                sum += x->raw;
                p.done = p.done + x->raw;
            }
            if (!ok || sum != a.size) ++bad;
            p.files = p.files + 1;
        }
        return OK;
    }

    // Убрать куски, на которые не ссылается ни одна копия. Не прочиталась хотя бы одна копия -
    // не трогаем ничего: её куски выглядели бы лишними.
    Result clean(Progress& p, u32* removed = nullptr) {
        if (Result r = loadIndex(); r != OK) return r;
        Buf<u32> list;
        Buf<u8> live;
        snaps(list);
        if (!live.size(index.n)) return NOMEM;
        Snap s;
        for (u64 i = 0; i < list.n; ++i) {
            if (p.stop) return STOPPED;
            if (Result r = loadSnap(list[i], s); r != OK) return r;
            for (u64 k = 0; k < s.refs.n; ++k) if (const Piece* x = find(s.refs[k])) live[(u64)(x - index.d)] = 1;
        }
        Buf<u32> dead;
        pack.clear(); table.clear();
        u64 end = 0;                                       // куски одной пачки в списке идут подряд
        for (u64 i = 0; i < packs.n; ++i) {
            if (packs[i].bad) continue;                    // чужое или недописанное не удаляем молча
            u64 all = 0, need = 0, from = end;
            for (; end < index.n && index[end].pack == packs[i].no; ++end) { all += index[end].stored; if (live[end]) need += index[end].stored; }
            if (need * 2 >= all && need) continue;
            if (need) {
                for (u64 k = from; k < end; ++k) {
                    if (!live[k]) continue;
                    if (p.stop) return STOPPED;
                    if (Result r = carry(index[k], p); r != OK) return r;
                }
            }
            if (!dead.push(packs[i].no)) return NOMEM;
        }
        // Старые пачки уходят, только когда всё нужное из них записано заново.
        if (Result r = flush(p); r != OK) return r;
        for (u64 i = 0; i < dead.n; ++i) { char nm[24]; fileName(nm, 'p', dead[i], 6); if (st.remove(nm) && removed) ++*removed; }
        return loadIndex();
    }

    static bool number(const char* s, char kind, u32& n) {
        if (*s++ != kind) return false;
        u64 v = 0;
        int k = 0;
        for (; *s >= '0' && *s <= '9'; ++s, ++k) { v = v * 10 + (u64)(*s - '0'); if (v > ~0u) return false; }
        n = (u32)v;
        return k && s[0] == '.' && s[1] == 'y' && s[2] == 'v' && s[3] == 'k' && !s[4];
    }
    static void fileName(char* o, char kind, u32 n, int digits) {
        *o++ = kind;
        for (int i = digits; i--;) { o[i] = (char)('0' + n % 10); n /= 10; }
        o += digits;
        __builtin_memcpy(o, ".yvk", 5);
    }

private:
    struct Pack { u32 no; bool bad; };
    struct Row { Hash h; u32 raw, stored, flags; };
    static_assert(sizeof(Row) == 44);

    Storage& st;
    RandomFn rnd;
    Buf<Pack> packs;
    Buf<u32> slots;
    u32 lastPack = 0, badPacks = 0;
    u64 doneBase = 0;
    Bytes pack;                                            // куски новой пачки, таблица отдельно
    Buf<Row> table;
    Bytes cache;
    Hash cacheHash = {};
    bool haveCache = false;
    u32 curStamp = 0, curNode = 0, curK = 0;
    u64 curAt = 0;

    static bool derive(const char* pass, const sealed::Params& p, u8* k) {
        u64 n = sealed::workSize(p), len = 0;
        while (pass[len]) ++len;
        u8* w = static_cast<u8*>(grab(n));
        bool ok = w && sealed::scrypt(pass, len, p, w, k, 32);
        if (w) drop(w);
        return ok;
    }
    // b: 12 байт под nonce, n байт данных, 16 под метку.
    void close(u8* b, u64 n, const void* aad, u64 an) {
        if (sealed_) {
            rnd(b, 12);
            br_poly1305_ctmul_run(key, b, b + 12, n, aad, an, b + 12 + n, br_chacha20_ct_run, 1);
            return;
        }
        Hash h = check(b + 12, n, aad, an);
        __builtin_memcpy(b, h.b, 12);
        __builtin_memcpy(b + 12 + n, h.b + 12, 16);
    }
    bool unseal(u8* b, u64 n, const void* aad, u64 an) {
        if (sealed_) {
            u8 tag[16], bad = 0;
            br_poly1305_ctmul_run(key, b, b + 12, n, aad, an, tag, br_chacha20_ct_run, 0);
            for (int i = 0; i < 16; ++i) bad |= tag[i] ^ b[12 + n + (u64)i];
            return !bad;
        }
        Hash h = check(b + 12, n, aad, an);
        return !__builtin_memcmp(b, h.b, 12) && !__builtin_memcmp(b + 12 + n, h.b + 12, 16);
    }
    static Hash check(const u8* d, u64 n, const void* aad, u64 an) {
        br_sha256_context c;
        Hash h;
        br_sha256_init(&c); br_sha256_update(&c, aad, an); br_sha256_update(&c, d, n); br_sha256_out(&c, h.b);
        return h;
    }
    // Длина сжатого, 0 - не сжимается, ~0 - нет памяти. out не короче n.
    static u64 squeeze(const u8* d, u64 n, u8* out) {
        if (n < 64) return 0;
        i32* head = static_cast<i32*>(grab(deflate::HASH_N * sizeof(i32)));
        if (!head) return ~0ull;
        // Фильмы и фото уже сжаты: пробуем на первых 64 КБ, чтобы не тратить время зря.
        constexpr u64 TRY = 64 << 10;
        u64 z = 1;
        if (n > TRY * 2) z = deflate::encode(d, TRY, out, TRY - TRY / 12, head);
        if (z) z = deflate::encode(d, n, out, n - n / 12, head);
        drop(head);
        return z;
    }

    static u64 slot0(const Hash& h) { u64 v; __builtin_memcpy(&v, h.b, 8); return v; }
    u64 slotOf(const Hash& h) const { return slot0(h) & (slots.n - 1); }
    bool rehash() {
        u64 n = 1024;
        while (n < index.n * 2 + 2) n *= 2;
        slots.clear();
        if (!slots.size(n)) return false;
        for (u64 i = 0; i < index.n; ++i) place(i);
        return true;
    }
    void place(u64 i) {
        u64 k = slotOf(index[i].h);
        while (slots[k]) { if (same(index[slots[k] - 1].h, index[i].h)) return; k = (k + 1) & (slots.n - 1); }
        slots[k] = (u32)i + 1;
    }
    bool addIndex(const Piece& p) {
        if (!index.push(p)) return false;
        if (index.n * 2 + 2 > slots.n) return rehash();
        place(index.n - 1);
        return true;
    }

    bool readTable(const Pack& p) {
        char nm[24];
        fileName(nm, 'p', p.no, 6);
        u8 h[PACK_HEAD];
        i64 size = st.size(nm);
        if (size < PACK_HEAD || st.read(nm, 0, h, PACK_HEAD) != PACK_HEAD || __builtin_memcmp(h, "YPACK1\0\0", 8)) return false;
        u32 n, zero;
        __builtin_memcpy(&n, h + 8, 4);
        __builtin_memcpy(&zero, h + 12, 4);
        u64 len = (u64)n * sizeof(Row);
        Bytes t;
        if (!n || zero || n > (64u << 20) / sizeof(Row) || PACK_HEAD + SEAL + len > (u64)size || !t.size(len + SEAL)) return false;
        if (st.read(nm, PACK_HEAD, t.d, len + SEAL) != (i64)(len + SEAL) || !unseal(t.d, len, h, PACK_HEAD)) return false;
        u64 off = PACK_HEAD + SEAL + len, was = index.n;
        for (u32 i = 0; i < n; ++i) {
            Row r;
            __builtin_memcpy(&r, t.d + 12 + i * sizeof(Row), sizeof(Row));
            u64 full = (u64)r.stored + (sealed_ ? SEAL : 0);
            if (!r.raw || r.raw > MAX_PIECE || r.stored > r.raw || off + full > (u64)size) { index.n = was; return false; }
            if (!index.push({ r.h, p.no, (u32)off, r.raw, r.stored, r.flags })) { index.n = was; return false; }
            off += full;
        }
        return true;
    }

    bool unchanged(const Node& a, const Node& o, const Snap& prev) const {
        if (o.dir() || o.mode & Node::LOST || a.size != o.size || !a.mtime) return false;
        // FAT хранит время через секунду: после перезагрузки оно может отличаться на одну-две.
        if ((a.mtime > o.mtime ? a.mtime - o.mtime : o.mtime - a.mtime) > 2) return false;
        // Время файлов идёт секундами: правка сразу после прошлой копии его могла не сменить.
        if (a.mtime + 5 >= prev.stamp) return false;
        for (u32 k = 0; k < o.pieces; ++k) if (!find(prev.refs[o.piece + k])) return false;
        return true;
    }

    // Файл могут менять, пока мы его читаем: в копию идёт то, что прочиталось на самом деле.
    Result file(Snap& next, u32 i, Source& src, Bytes& buf, Progress& p) {
        u64 off = 0, have = 0, total = 0;
        bool end = false;
        while (true) {
            while (!end && have < MAX_PIECE) {
                if (p.stop) return STOPPED;
                i64 got = src.read(i, off, buf.d + have, 512 << 10);
                if (got < 0) { next.refs.n = next.nodes[i].piece; next.nodes[i].pieces = 0; next.nodes[i].size = 0; next.nodes[i].mode |= Node::LOST; p.lost = p.lost + 1; return OK; }
                if (!got) { end = true; break; }
                off += (u64)got; have += (u64)got;
            }
            if (!have) break;
            u64 n = cut(buf.d, have);
            Hash h = sha(buf.d, n);
            if (!find(h)) if (Result r = add(h, buf.d, (u32)n, p); r != OK) return r;
            if (!next.refs.push(h)) return NOMEM;
            ++next.nodes[i].pieces;
            total += n; have -= n;
            __builtin_memmove(buf.d, buf.d + n, have);
            p.done = doneBase + (total < next.nodes[i].size ? total : next.nodes[i].size);
        }
        next.nodes[i].size = total;
        return OK;
    }

    Result add(const Hash& h, const u8* d, u32 n, Progress& p) {
        u64 at = pack.n;
        if (!pack.room(at + n + SEAL)) return NOMEM;
        u8* body = pack.d + at + (sealed_ ? 12 : 0);
        u64 z = squeeze(d, n, body);
        if (z == ~0ull) return NOMEM;
        u32 flags = z ? F_DEFLATE : 0;
        if (!z) { __builtin_memcpy(body, d, n); z = n; }
        if (sealed_) close(pack.d + at, z, nullptr, 0);
        pack.n = at + z + (sealed_ ? SEAL : 0);
        if (!table.push({ h, n, (u32)z, flags }) || !addIndex({ h, 0, (u32)at, n, (u32)z, flags })) return NOMEM;
        return pack.n >= packFull ? flush(p) : OK;
    }
    // Перенести кусок в новую пачку как есть, не расшифровывая.
    Result carry(const Piece& x, Progress& p) {
        u64 full = x.stored + (sealed_ ? SEAL : 0), at = pack.n;
        char nm[24];
        fileName(nm, 'p', x.pack, 6);
        if (!pack.size(at + full)) return NOMEM;
        if (st.read(nm, x.off, pack.d + at, full) != (i64)full) { pack.n = at; return BROKEN; }
        if (!table.push({ x.h, x.raw, x.stored, x.flags })) return NOMEM;
        return pack.n >= packFull ? flush(p) : OK;
    }
    Result flush(Progress& p) {
        if (!table.n) return OK;
        Bytes out;
        const u64 len = table.n * sizeof(Row), base = PACK_HEAD + SEAL + len;
        if (!out.size(base + pack.n)) return NOMEM;
        u32 n = (u32)table.n, no = lastPack + 1;
        __builtin_memcpy(out.d, "YPACK1\0\0", 8);
        __builtin_memcpy(out.d + 8, &n, 4);
        __builtin_memcpy(out.d + PACK_HEAD + 12, table.d, len);
        close(out.d + PACK_HEAD, len, out.d, PACK_HEAD);
        __builtin_memcpy(out.d + base, pack.d, pack.n);
        char nm[24];
        fileName(nm, 'p', no, 6);
        if (!st.save(nm, out.d, out.n)) {
            // Куски никуда не легли: забыть их, иначе следующая копия сослалась бы на пустоту.
            pack.clear(); table.clear();
            loadIndex();
            return NO_WRITE;
        }
        lastPack = no;
        for (u64 i = 0; i < index.n; ++i) if (!index[i].pack) { index[i].pack = no; index[i].off += (u32)base; }
        if (!packs.push({ no, false })) return NOMEM;
        p.stored = p.stored + out.n;
        pack.clear(); table.clear();
        return OK;
    }
};
}
