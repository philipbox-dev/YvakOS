// ЫвакОС - ЫвакCC: машинный код x86-64, типы, имена (см. cc_impl.hpp).
#include "cc_impl.hpp"
#include "../lib/string.h"

namespace yvak::cc {

// --- Ошибки ---
bool C::isWord(const char* w) const {
    const Token& t = tk[pos];
    if (t.k != TK_ID) return false;
    int l = (int)strlen(w);
    return t.len == l && !memcmp(t.s, w, (u64)l);
}

void C::errorAt(const Token& t, const char* msg) {
    if (err) return;
    err = true;
    if (!errBuf || errCap <= 0) return;
    int k = 0;
    auto put = [&](const char* s, int n) { for (int i = 0; (n < 0 ? s[i] != 0 : i < n) && k < errCap - 1; ++i) errBuf[k++] = s[i]; };
    char num[12]; int q = 0, v = t.line; do { num[q++] = (char)('0' + v % 10); v /= 10; } while (v);
    put(t.lib ? "библиотека, строка " : "строка ", -1);
    while (q && k < errCap - 1) errBuf[k++] = num[--q];
    put(": ", -1); put(msg, -1);
    if (t.k != TK_EOF && t.len > 0 && t.len < 40) { put(" (возле \"", -1); put(t.s, t.len); put("\")", -1); }
    errBuf[k] = 0;
}

void C::error(const char* msg) { errorAt(tk[pos], msg); }

void C::expect(int k, const char* what) {
    if (accept(k)) return;
    char m[64] = "ожидалось ";
    int l = (int)strlen(m);
    for (int i = 0; what[i] && l < 62; ++i) m[l++] = what[i];
    m[l] = 0;
    error(m);
}

// --- Машинный код ---
void C::movImm(i64 v) {
    if (v >= 0 && v <= 0x7FFFFFFF) { b(0xB8); d32((u32)v); }               // mov eax, imm32
    else if (v < 0 && v >= -0x80000000LL) { b3(0x48, 0xC7, 0xC0); d32((u32)v); }  // mov rax, simm32
    else { b2(0x48, 0xB8); if (!mute) code.push64((u64)v); }
}

void C::popReg(int r) {
    static const u8 R[6] = { 0x5F, 0x5E, 0x5A, 0x59, 0x58, 0x59 };     // rdi rsi rdx rcx r8 r9
    if (r >= 4) b(0x41);
    b(R[r]);
}

void C::load(Type* t) {
    switch (t->k) {
        case TY_CHAR:  if (t->uns) b3(0x0F, 0xB6, 0x00); else { b(0x48); b3(0x0F, 0xBE, 0x00); } break;
        case TY_SHORT: if (t->uns) b3(0x0F, 0xB7, 0x00); else { b(0x48); b3(0x0F, 0xBF, 0x00); } break;
        case TY_INT:   if (t->uns) b2(0x8B, 0x00); else b3(0x48, 0x63, 0x00); break;
        case TY_LONG: case TY_PTR: case TY_DOUBLE: b3(0x48, 0x8B, 0x00); break;
        default: break;     // массив, структура: значение и есть адрес
    }
}

// [rdi] = rax
void C::store(Type* t) {
    switch (t->size) {
        case 1: b2(0x88, 0x07); break;
        case 2: b3(0x66, 0x89, 0x07); break;
        case 4: b2(0x89, 0x07); break;
        default: b3(0x48, 0x89, 0x07); break;
    }
}

void C::castTo(Type* from, Type* to) {
    if (to && from && isFlt(to) && isInt(from)) {
        b(0xF2); b(0x48); b3(0x0F, 0x2A, 0xC0);      // cvtsi2sd xmm0, rax
        b(0x66); b(0x48); b3(0x0F, 0x7E, 0xC0);      // movq rax, xmm0
        return;
    }
    if (to && from && isFlt(from) && isInt(to)) {
        b(0x66); b(0x48); b3(0x0F, 0x6E, 0xC0);      // movq xmm0, rax
        b(0xF2); b(0x48); b3(0x0F, 0x2C, 0xC0);      // cvttsd2si rax, xmm0
        from = tLong;
    }
    if (!to || to->k == TY_VOID || !isInt(to) || to->size == 8) return;
    if (from && isInt(from) && from->size < to->size && from->uns == to->uns) return;
    switch (to->size) {
        case 1: if (to->uns) b3(0x0F, 0xB6, 0xC0); else { b(0x48); b3(0x0F, 0xBE, 0xC0); } break;
        case 2: if (to->uns) b3(0x0F, 0xB7, 0xC0); else { b(0x48); b3(0x0F, 0xBF, 0xC0); } break;
        case 4: if (to->uns) b2(0x89, 0xC0); else b3(0x48, 0x63, 0xC0); break;
        default: break;
    }
}

void C::leaLocal(i64 off) { b3(0x48, 0x8D, 0x85); d32((u32)off); }

void C::addFix(Fix kind, i64 target) {
    if (mute) return;
    if (nfix == capFix) {
        int nc = capFix ? capFix * 2 : 256;
        Fixup* nf = static_cast<Fixup*>(a.alloc(sizeof(Fixup) * (u64)nc));
        if (!nf) { err = true; return; }
        if (fix) memcpy(nf, fix, sizeof(Fixup) * (u64)nfix);
        fix = nf; capFix = nc;
    }
    fix[nfix++] = { here(), kind, target, tk[pos].line };
}

void C::leaRip(Fix kind, i64 target) { b3(0x48, 0x8D, 0x05); addFix(kind, target); d32(0); }

u32 C::jmp() { b(0xE9); u32 at = here(); d32(0); return at; }
u32 C::jcc(u8 cc) { b2(0x0F, cc); u32 at = here(); d32(0); return at; }
void C::patchTo(u32 at, u32 target) { if (!mute) code.put32(at, target - (at + 4)); }
void C::patch(u32 at) { patchTo(at, here()); }
void C::jmpTo(u32 target) { b(0xE9); d32(target - (here() + 4)); }

void C::callFunc(int fi) { b(0xE8); addFix(FIX_CALL, fi); d32(0); }

// Шесть значений лежат на стеке в порядке n, a, b, c, d, e.
void C::syscall(int) {
    if (!hostSyscall) {
        b2(0x41, 0x58); b2(0x41, 0x5A); b(0x5A); b(0x5E); b(0x5F); b(0x58);   // r8 r10 rdx rsi rdi rax
        b2(0xCD, 0x80);
        return;
    }
    // Проверка на хосте: тот же вызов уходит обычной функции, стек выравниваем ради неё.
    b2(0x41, 0x59); b2(0x41, 0x58); b(0x59); b(0x5A); b(0x5E); b(0x5F);     // r9 r8 rcx rdx rsi rdi
    b2(0x48, 0xB8); if (!mute) code.push64(hostSyscall);
    b3(0x49, 0x89, 0xE3); b(0x48); b3(0x83, 0xE4, 0xF0);                     // mov r11,rsp; and rsp,-16
    b2(0x41, 0x53); b2(0x41, 0x53); b2(0xFF, 0xD0);                          // push r11 x2; call rax
    b(0x48); b2(0x8B, 0x64); b2(0x24, 0x08);                                 // mov rsp,[rsp+8]
}

// Копия size байт из [rax] в [rdi]; в rax остаётся адрес назначения.
void C::memcpyRdiRax(int size) {
    b3(0x48, 0x89, 0xC6);                   // mov rsi, rax
    b(0x57);                                // push rdi
    b3(0x48, 0xC7, 0xC1); d32((u32)size);   // mov rcx, size
    b2(0xF3, 0xA4);                         // rep movsb
    b(0x58);                                // pop rax
}

void C::prologue(u32& frameFix) {
    b(0x55); b3(0x48, 0x89, 0xE5);
    b3(0x48, 0x81, 0xEC); frameFix = here(); d32(0);
}
void C::epilogue() { b(0xC9); b(0xC3); }

// --- Типы ---
Type* C::newType(Kind k, int size, int align) {
    Type* t = static_cast<Type*>(a.alloc(sizeof(Type)));
    if (!t) { err = true; return tInt; }
    t->k = k; t->size = size; t->align = align; t->complete = true;
    return t;
}
Type* C::ptrTo(Type* base) { Type* t = newType(TY_PTR, 8, 8); t->base = base; t->uns = true; return t; }
Type* C::arrayOf(Type* base, int len) {
    Type* t = newType(TY_ARR, base->size * (len < 0 ? 0 : len), base->align);
    t->base = base; t->len = len; t->complete = len >= 0;
    return t;
}
Type* C::funcType(Type* ret) { Type* t = newType(TY_FUNC, 1, 1); t->base = ret; return t; }

Type* C::arith(Type* x, Type* y) {
    if (x->size == 8 || y->size == 8) return (x->size == 8 && x->uns) || (y->size == 8 && y->uns) ? tULong : tLong;
    return (x->size == 4 && x->uns) || (y->size == 4 && y->uns) ? tUInt : tInt;
}

// --- Имена ---
static bool same(const char* a, int al, const char* b, int bl) { return al == bl && !memcmp(a, b, (u64)al); }

Var* C::findVar(const Token& t) {
    for (int d = depth; d >= 1; --d)
        for (Var* v = scope[d]; v; v = v->next) if (same(v->name, v->len, t.s, t.len)) return v;
    for (Var* v = globals; v; v = v->next) if (same(v->name, v->len, t.s, t.len)) return v;
    return nullptr;
}

Var* C::declare(const Token& name, Type* t, bool global) {
    Var* v = static_cast<Var*>(a.alloc(sizeof(Var)));
    if (!v) { err = true; return nullptr; }
    v->name = name.s; v->len = name.len; v->t = t; v->global = global;
    Var*& head = global || depth == 0 ? globals : scope[depth];
    for (Var* o = head; o; o = o->next)
        if (same(o->name, o->len, name.s, name.len) && !o->isTypedef && !global) { errorAt(name, "имя уже объявлено в этом блоке"); break; }
    v->next = head; head = v;
    return v;
}

Tag* C::findTag(const Token& t) {
    for (int d = depth; d >= 0; --d)
        for (Tag* g = tags[d]; g; g = g->next) if (same(g->name, g->len, t.s, t.len)) return g;
    return nullptr;
}

int C::findFunc(const char* s, int len) {
    for (int i = 0; i < nfuncs; ++i) if (same(funcs[i].name, funcs[i].len, s, len)) return i;
    return -1;
}

int C::addFunc(const Token& name, Type* t, bool fromLib) {
    int i = findFunc(name.s, name.len);
    if (i >= 0) {
        if (t) funcs[i].t = t;
        return i;
    }
    if (nfuncs == capFuncs) {
        int nc = capFuncs ? capFuncs * 2 : 128;
        Func* nf = static_cast<Func*>(a.alloc(sizeof(Func) * (u64)nc));
        if (!nf) { err = true; return 0; }
        if (funcs) memcpy(nf, funcs, sizeof(Func) * (u64)nfuncs);
        funcs = nf; capFuncs = nc;
    }
    Func& f = funcs[nfuncs];
    f.name = name.s; f.len = name.len; f.t = t; f.off = -1; f.fromLib = fromLib; f.line = name.line;
    return nfuncs++;
}
}
