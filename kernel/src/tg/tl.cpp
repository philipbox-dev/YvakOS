// ЫвакОС - разбор TL. Всё, что приходит из сети, чужое: каждая длина проверяется,
// глубина ограничена, неизвестный конструктор обрывает разбор, а не память.
#include "io.hpp"
#include "tl.hpp"
#include "../lib/string.h"

namespace yvak::tg {
namespace {
constexpr int MAX_DEPTH = 48;
constexpr u64 CHUNK = 64 * 1024;

struct __attribute__((packed)) CtorRec { u32 id, name, type, first, count; };
struct __attribute__((packed)) FieldRec { u32 name; u8 kind, elem, flagField, bit; };
constexpr u8 NO_FLAG = 0xFF;

const CtorRec* g_ctors = nullptr;
const FieldRec* g_fields = nullptr;
const char* g_pool = nullptr;
u32 g_nctors = 0;

const CtorRec* findCtor(u32 id) {
    u32 lo = 0, hi = g_nctors;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (g_ctors[mid].id == id) return &g_ctors[mid];
        if (g_ctors[mid].id < id) lo = mid + 1; else hi = mid;
    }
    return nullptr;
}

const u8* copyZ(Arena& a, const u8* s, u32 n) {
    u8* d = (u8*)a.get((u64)n + 1);
    if (!d) return nullptr;
    if (n) memcpy(d, s, n);
    d[n] = 0;
    return d;
}

const Obj* parseObj(Reader& r, Arena& a, int depth);

bool parseVal(Reader& r, Arena& a, u8 kind, u8 elem, Val& v, int depth);

const Vec* parseVec(Reader& r, Arena& a, u8 elem, int depth) {
    if (r.u32le() != C_VECTOR) { r.ok = false; return nullptr; }
    u32 n = r.u32le();
    // Каждый элемент занимает хотя бы четыре байта, большее число это вранье.
    if (!r.ok || n > r.left() / 4) { r.ok = false; return nullptr; }
    Vec* out = (Vec*)a.get(sizeof(Vec));
    Val* it = n ? (Val*)a.get((u64)n * sizeof(Val)) : nullptr;
    if (!out || (n && !it)) { r.ok = false; return nullptr; }
    out->n = (int)n;
    out->items = it;
    for (u32 i = 0; i < n; ++i)
        if (!parseVal(r, a, elem, 0, it[i], depth)) return nullptr;
    return out;
}

bool parseVal(Reader& r, Arena& a, u8 kind, u8 elem, Val& v, int depth) {
    v.kind = kind;
    v.i = 0;
    switch (kind) {
        case K_INT: case K_FLAGS: v.i = (i32)r.u32le(); break;
        case K_LONG: v.i = r.i64le(); break;
        case K_DOUBLE: { u64 u = (u64)r.i64le(); memcpy(&v.d, &u, 8); break; }
        case K_BYTES: {
            Bytes b = r.bytes();
            v.b.p = r.ok ? copyZ(a, b.p, b.n) : nullptr;
            v.b.n = b.n;
            if (!v.b.p) r.ok = false;
            break;
        }
        case K_BOOL: { u32 c = r.u32le(); v.i = c == C_boolTrue; if (c != C_boolTrue && c != C_boolFalse) r.ok = false; break; }
        case K_TRUE: v.i = 1; break;
        case K_I128: case K_I256: {
            u32 n = kind == K_I128 ? 16 : 32;
            u8* d = (u8*)a.get(n);
            if (!d || !r.raw(d, n)) { r.ok = false; break; }
            v.b.p = d;
            v.b.n = n;
            break;
        }
        case K_OBJ: v.o = parseObj(r, a, depth + 1); break;
        case K_VEC: v.v = parseVec(r, a, elem, depth + 1); break;
        default: r.ok = false;
    }
    return r.ok;
}

const Obj* parseBody(Reader& r, Arena& a, const CtorRec* c, u32 id, int depth) {
    Obj* o = (Obj*)a.get(sizeof(Obj));
    Val* f = c->count ? (Val*)a.get((u64)c->count * sizeof(Val)) : nullptr;
    if (!o || (c->count && !f)) { r.ok = false; return nullptr; }
    o->id = id;
    o->nf = (int)c->count;
    o->f = f;
    o->ctor = c;
    for (u32 i = 0; i < c->count; ++i) {
        const FieldRec& fr = g_fields[c->first + i];
        if (fr.flagField != NO_FLAG) {
            u32 bits = (u32)f[fr.flagField].i;
            if (!(bits & (1u << fr.bit))) { f[i].kind = K_NONE; f[i].i = 0; continue; }
        }
        if (!parseVal(r, a, fr.kind, fr.elem, f[i], depth)) return nullptr;
    }
    return o;
}

const Obj* parseObj(Reader& r, Arena& a, int depth) {
    if (depth > MAX_DEPTH) { r.ok = false; return nullptr; }
    u32 id = r.u32le();
    if (!r.ok) return nullptr;
    const CtorRec* c = findCtor(id);
    if (!c) { r.ok = false; return nullptr; }
    return parseBody(r, a, c, id, depth);
}
}

bool tlInit(const u8* t, u64 size) {
    if (size < 16 || memcmp(t, "YTL1", 4)) return false;
    u32 nc, nf, ns;
    memcpy(&nc, t + 4, 4); memcpy(&nf, t + 8, 4); memcpy(&ns, t + 12, 4);
    if (16 + (u64)nc * sizeof(CtorRec) + (u64)nf * sizeof(FieldRec) + ns != size) return false;
    g_ctors = (const CtorRec*)(t + 16);
    g_fields = (const FieldRec*)(g_ctors + nc);
    g_pool = (const char*)(g_fields + nf);
    g_nctors = nc;
    return true;
}

const char* tlName(u32 id) {
    const CtorRec* c = findCtor(id);
    return c ? g_pool + c->name : "?";
}

Arena::~Arena() {
    while (head_) { Chunk* n = head_->next; io::release(head_); head_ = n; }
}

void* Arena::get(u64 n) {
    n = (n + 7) & ~7ull;
    if (!head_ || head_->used + n > head_->cap) {
        u64 cap = n > CHUNK ? n : CHUNK;
        Chunk* c = (Chunk*)io::alloc(sizeof(Chunk) + cap);
        if (!c) return nullptr;
        c->next = head_;
        c->used = 0;
        c->cap = cap;
        head_ = c;
    }
    void* p = (u8*)(head_ + 1) + head_->used;
    head_->used += n;
    return p;
}

const Val* Obj::get(const char* name) const {
    const CtorRec* c = (const CtorRec*)ctor;
    for (int i = 0; i < nf; ++i)
        if (!strcmp(g_pool + g_fields[c->first + i].name, name)) return f[i].kind == K_NONE ? nullptr : &f[i];
    return nullptr;
}

i64 Obj::num(const char* name, i64 def) const {
    const Val* v = get(name);
    return v ? v->i : def;
}

const char* Obj::str(const char* name) const {
    const Val* v = get(name);
    return v && v->kind == K_BYTES ? (const char*)v->b.p : "";
}

Bytes Obj::bytes(const char* name) const {
    const Val* v = get(name);
    return v && (v->kind == K_BYTES || v->kind == K_I128 || v->kind == K_I256) ? v->b : Bytes{ nullptr, 0 };
}

const Obj* Obj::obj(const char* name) const {
    const Val* v = get(name);
    return v && v->kind == K_OBJ ? v->o : nullptr;
}

const Vec* Obj::vec(const char* name) const {
    const Val* v = get(name);
    return v && v->kind == K_VEC ? v->v : nullptr;
}

u32 Reader::u32le() {
    if (left() < 4) { ok = false; return 0; }
    u32 v;
    memcpy(&v, p, 4);
    p += 4;
    return v;
}

i64 Reader::i64le() {
    if (left() < 8) { ok = false; return 0; }
    i64 v;
    memcpy(&v, p, 8);
    p += 8;
    return v;
}

bool Reader::raw(void* out, u64 n) {
    if (left() < n) { ok = false; return false; }
    memcpy(out, p, n);
    p += n;
    return true;
}

Bytes Reader::bytes() {
    if (left() < 1) { ok = false; return { nullptr, 0 }; }
    u32 n = p[0], head = 1;
    if (n == 254) {
        if (left() < 4) { ok = false; return { nullptr, 0 }; }
        n = p[1] | (u32)p[2] << 8 | (u32)p[3] << 16;
        head = 4;
    } else if (n == 255) {
        ok = false;
        return { nullptr, 0 };
    }
    u64 total = ((u64)head + n + 3) & ~3ull;
    if (left() < total) { ok = false; return { nullptr, 0 }; }
    Bytes b{ p + head, n };
    p += total;
    return b;
}

const Obj* tlParse(Reader& r, Arena& a) {
    // Самый короткий ответ это голый конструктор без полей: boolTrue на upload.saveFilePart,
    // 4 байта. Порог в 8 байт резал его, и отправка фото падала на первом же куске.
    if (r.left() < 4) { r.ok = false; return nullptr; }
    u32 id;
    memcpy(&id, r.p, 4);
    if (id != C_VECTOR) return parseObj(r, a, 0);
    if (r.left() < 8) { r.ok = false; return nullptr; }
    // Вектор верхнего уровня, например ответ users.getUsers. Схема про него
    // ничего не знает, поэтому оборачиваю: у такого Obj только f[0].v.
    Obj* o = (Obj*)a.get(sizeof(Obj));
    Val* f = (Val*)a.get(sizeof(Val));
    if (!o || !f) { r.ok = false; return nullptr; }
    f->kind = K_VEC;
    f->v = parseVec(r, a, K_OBJ, 0);
    o->id = C_VECTOR;
    o->nf = 0;
    o->f = f;
    o->ctor = nullptr;
    return r.ok ? o : nullptr;
}

Out::~Out() { if (p_) io::release(p_); }

bool Out::room(u64 n) {
    if (!ok_) return false;
    if ((u64)n_ + n <= cap_) return true;
    u64 cap = cap_ ? (u64)cap_ * 2 : 256;
    while (cap < (u64)n_ + n) cap *= 2;
    if (cap > 0x7FFFFFFF) { ok_ = false; return false; }
    u8* np = (u8*)io::alloc(cap);
    if (!np) { ok_ = false; return false; }
    if (n_) memcpy(np, p_, n_);
    if (p_) io::release(p_);
    p_ = np;
    cap_ = (u32)cap;
    return true;
}

Out& Out::raw(const void* d, u64 n) {
    if (n && room(n)) { memcpy(p_ + n_, d, n); n_ += (u32)n; }
    return *this;
}

Out& Out::u32le(u32 v) { return raw(&v, 4); }
Out& Out::i64le(i64 v) { return raw(&v, 8); }

Out& Out::bytes(const void* d, u64 n) {
    u8 head[4];
    u32 hn = 1;
    if (n < 254) {
        head[0] = (u8)n;
    } else {
        head[0] = 254; head[1] = (u8)n; head[2] = (u8)(n >> 8); head[3] = (u8)(n >> 16);
        hn = 4;
    }
    raw(head, hn);
    raw(d, n);
    static const u8 zero[4] = {};
    raw(zero, (4 - ((hn + n) & 3)) & 3);
    return *this;
}

Out& Out::str(const char* s) { return bytes(s, strlen(s)); }
}
