// ЫвакОС - ЫвакCC: типы в объявлениях, операторы, функции, глобальные (см. cc_impl.hpp).
#include "cc_impl.hpp"
#include "../lib/string.h"

namespace yvak::cc {
namespace {
const char* const TYPE_WORDS[] = {
    "void", "char", "short", "int", "long", "signed", "unsigned", "struct", "union", "enum",
    "typedef", "static", "extern", "const", "volatile", "inline", "register", "func", "_Bool", "double", "float",
};
i64 alignUp(i64 v, i64 a) { return a > 1 ? (v + a - 1) / a * a : v; }
}

bool C::isTypeStart() {
    if (!is(TK_ID)) return false;
    for (const char* w : TYPE_WORDS) if (isWord(w)) return true;
    Var* v = findVar(cur());
    return v && v->isTypedef;
}

// --- Типы в объявлениях ---
Type* C::declSpec(bool* isTypedef, bool* isStatic) {
    int nLong = 0, nShort = 0, nChar = 0, nInt = 0, nVoid = 0, nDouble = 0;
    bool uns = false, sign = false;
    Type* given = nullptr;
    if (isTypedef) *isTypedef = false;
    if (isStatic) *isStatic = false;
    for (;;) {
        if (acceptWord("typedef")) { if (isTypedef) *isTypedef = true; continue; }
        if (acceptWord("static")) { if (isStatic) *isStatic = true; continue; }
        if (acceptWord("extern") || acceptWord("const") || acceptWord("volatile") || acceptWord("inline") || acceptWord("register")) continue;
        if (acceptWord("void")) { ++nVoid; continue; }
        if (acceptWord("char") || acceptWord("_Bool")) { ++nChar; continue; }
        if (acceptWord("short")) { ++nShort; continue; }
        if (acceptWord("int") || acceptWord("func")) { ++nInt; continue; }
        if (acceptWord("long")) { ++nLong; continue; }
        if (acceptWord("double") || acceptWord("float")) { ++nDouble; continue; }
        if (acceptWord("unsigned")) { uns = true; continue; }
        if (acceptWord("signed")) { sign = true; continue; }
        if (acceptWord("struct")) { given = structDecl(false); continue; }
        if (acceptWord("union")) { given = structDecl(true); continue; }
        if (acceptWord("enum")) { enumDecl(); ++nInt; continue; }
        if (!given && !nVoid && !nChar && !nShort && !nInt && !nLong && !nDouble && !uns && !sign && is(TK_ID)) {
            Var* v = findVar(cur());
            if (v && v->isTypedef) { given = v->t; ++pos; continue; }
        }
        break;
    }
    if (given) return given;
    if (nVoid) return tVoid;
    if (nDouble) return tDouble;
    if (nChar) return uns ? tUChar : tChar;
    if (nShort) return uns ? tUShort : tShort;
    if (nLong) return uns ? tULong : tLong;
    if (nInt || uns || sign) return uns ? tUInt : tInt;
    error("ожидался тип");
    return tInt;
}

Type* C::declarator(Type* base, const Token** name) {
    while (accept('*')) { base = ptrTo(base); while (acceptWord("const") || acceptWord("volatile")) {} }
    if (name) *name = nullptr;
    // Указатель на функцию: int (*имя)(int, int), массив таких: int (*ops[4])(int).
    if (is('(') && tk[pos + 1].k == '*') {
        ++pos;
        int stars = 0;
        while (accept('*')) ++stars;
        if (is(TK_ID) && !isTypeStart()) { if (name) *name = &tk[pos]; ++pos; }
        int arr = -2;
        if (accept('[')) {
            arr = -1;
            if (!accept(']')) { arr = (int)constExpr(); expect(']', "']'"); }
        }
        expect(')', "')' после указателя на функцию");
        Type* t = typeSuffix(base);
        for (int i = 0; i < stars; ++i) t = ptrTo(t);
        return arr == -2 ? t : arrayOf(t, arr);
    }
    if (is(TK_ID) && !isTypeStart()) { if (name) *name = &tk[pos]; ++pos; }
    return typeSuffix(base);
}

Type* C::typeSuffix(Type* t) {
    if (accept('[')) {
        int len = -1;
        if (!accept(']')) { len = (int)constExpr(); expect(']', "']'"); if (len < 0) error("размер массива меньше нуля"); }
        Type* inner = typeSuffix(t);
        return arrayOf(inner, len);
    }
    if (!accept('(')) return t;
    Type* f = funcType(t);
    if (isWord("void") && tk[pos + 1].k == ')') ++pos;
    Member** tail = &f->mem;
    while (!is(')') && !err) {
        if (accept(TK_ELLIPSIS)) { f->variadic = true; break; }
        Type* pt = declSpec(nullptr, nullptr);
        const Token* pn = nullptr;
        pt = declarator(pt, &pn);
        if (pt->k == TY_ARR) pt = ptrTo(pt->base);
        Member* m = static_cast<Member*>(a.alloc(sizeof(Member)));
        if (!m) { err = true; break; }
        m->t = pt;
        if (pn) { m->name = pn->s; m->len = pn->len; }
        *tail = m; tail = &m->next;
        ++f->len;
        if (!accept(',')) break;
    }
    expect(')', "')' после параметров");
    if (f->len > MAX_ARGS) error("больше шестнадцати параметров нельзя");
    return f;
}

Type* C::typeName() {
    Type* t = declSpec(nullptr, nullptr);
    return declarator(t, nullptr);
}

Type* C::structDecl(bool isUnion) {
    const Token* tag = nullptr;
    if (is(TK_ID)) { tag = &cur(); ++pos; }
    if (tag && !is('{')) {
        Tag* g = findTag(*tag);
        if (g) return g->t;
    }
    Type* t = nullptr;
    if (tag) for (Tag* g = tags[depth]; g; g = g->next) if (g->len == tag->len && !memcmp(g->name, tag->s, (u64)tag->len)) t = g->t;
    if (!t) {
        t = newType(TY_STRUCT, 0, 1);
        t->complete = false; t->isUnion = isUnion;
        if (tag) {
            Tag* g = static_cast<Tag*>(a.alloc(sizeof(Tag)));
            if (!g) { err = true; return t; }
            g->name = tag->s; g->len = tag->len; g->t = t; g->next = tags[depth]; tags[depth] = g;
        }
    }
    if (!accept('{')) return t;
    Member** tail = &t->mem;
    i64 off = 0, size = 0;
    int align = 1;
    while (!accept('}') && !err) {
        Type* base = declSpec(nullptr, nullptr);
        do {
            const Token* nm = nullptr;
            Type* mt = declarator(base, &nm);
            if (!mt->complete) { error("поле неизвестного размера"); return t; }
            Member* m = static_cast<Member*>(a.alloc(sizeof(Member)));
            if (!m) { err = true; return t; }
            m->t = mt;
            if (nm) { m->name = nm->s; m->len = nm->len; }
            if (mt->align > align) align = mt->align;
            if (isUnion) { m->off = 0; if (mt->size > size) size = mt->size; }
            else { off = alignUp(off, mt->align); m->off = (int)off; off += mt->size; size = off; }
            *tail = m; tail = &m->next;
        } while (accept(','));
        expect(';', "';' после поля");
    }
    t->size = (int)alignUp(size, align); t->align = align; t->complete = true;
    return t;
}

void C::enumDecl() {
    if (is(TK_ID) && tk[pos + 1].k != '{') { ++pos; return; }
    if (is(TK_ID)) ++pos;
    expect('{', "'{'");
    i64 val = 0;
    while (!accept('}') && !err) {
        if (!is(TK_ID)) { error("ожидалось имя"); return; }
        const Token& nm = cur(); ++pos;
        if (accept('=')) val = constExpr();
        Var* v = declare(nm, tInt, depth == 0);
        if (v) { v->isEnum = true; v->enumVal = val; }
        ++val;
        if (!accept(',')) { expect('}', "'}'"); break; }
    }
}

// --- Начальные значения ---
void C::addrOf(i64 off, bool global) { if (global) leaRip(FIX_DATA, off); else leaLocal(off); }

void C::zeroLocal(i64 off, int size) {
    b3(0x48, 0x8D, 0xBD); d32((u32)off);        // lea rdi, [rbp+off]
    b2(0x31, 0xC0);
    b3(0x48, 0xC7, 0xC1); d32((u32)size);
    b2(0xF3, 0xAA);                              // rep stosb
}

// Сколько элементов у массива без размера: int a[] = {1, 2, 3} или char s[] = "...".
int C::initCount() {
    if (is(TK_STR)) { int n = 1; for (int i = pos; tk[i].k == TK_STR; ++i) n += tk[i].slen; return n; }
    if (!is('{')) return 0;
    int depthB = 0, n = 0;
    bool any = false;
    for (int i = pos; tk[i].k != TK_EOF; ++i) {
        int k = tk[i].k;
        if (k == '{' || k == '(' || k == '[') { if (++depthB > 1 || k != '{') {} continue; }
        if (k == '}' || k == ')' || k == ']') { if (--depthB == 0) return any ? n + 1 : n; continue; }
        if (depthB == 1 && k == ',') { ++n; any = false; continue; }
        if (depthB == 1) any = true;
    }
    return n;
}

void C::initializer(Type* t, i64 off, bool global) {
    if (t->k == TY_ARR && t->base->k == TY_CHAR && is(TK_STR)) {
        u32 at = rodata.len;
        int n = 0;
        while (is(TK_STR)) { const Token& s = cur(); for (int i = 0; i < s.slen; ++i, ++n) rodata.push((u8)s.str[i]); ++pos; }
        rodata.push(0);
        int len = n + 1 < t->size ? n + 1 : t->size;
        addrOf(off, global); b3(0x48, 0x89, 0xC7);
        leaRip(FIX_RODATA, at);
        memcpyRdiRax(len);
        return;
    }
    if (accept('{')) {
        if (t->k == TY_ARR) {
            int esize = t->base->size;
            for (int i = 0; !is('}') && !err; ++i) {
                if (t->len >= 0 && i >= t->len) { error("значений больше, чем места в массиве"); return; }
                initializer(t->base, off + (i64)i * esize, global);
                if (!accept(',')) break;
            }
        } else if (t->k == TY_STRUCT) {
            for (Member* m = t->mem; m && !is('}') && !err; m = t->isUnion ? nullptr : m->next) {
                initializer(m->t, off + m->off, global);
                if (!accept(',')) break;
            }
        } else {
            initializer(t, off, global);
            accept(',');
        }
        expect('}', "'}'");
        return;
    }
    Val v = rvalue(assign());
    if (t->k == TY_STRUCT) {
        if (v.t != t) { error("структуру можно взять только того же типа"); return; }
        pushRax(); addrOf(off, global); b3(0x48, 0x89, 0xC7); b(0x58);
        memcpyRdiRax(t->size);
        return;
    }
    if (t->k == TY_ARR) { error("массиву нужны значения в фигурных скобках"); return; }
    castTo(v.t, t);
    pushRax(); addrOf(off, global); b3(0x48, 0x89, 0xC7); b(0x58);
    store(t);
}

void C::localDecl() {
    bool td = false;
    Type* base = declSpec(&td, nullptr);
    if (accept(';')) return;
    do {
        const Token* nm = nullptr;
        Type* t = declarator(base, &nm);
        if (!nm) { error("ожидалось имя переменной"); return; }
        if (td) { Var* v = declare(*nm, t, false); if (v) v->isTypedef = true; continue; }
        if (t->k == TY_VOID) { errorAt(*nm, "переменная не может быть void"); return; }
        if (t->k == TY_ARR && t->len < 0 && is('=')) { ++pos; int n = initCount(); --pos; t = arrayOf(t->base, n); }
        if (!t->complete) { errorAt(*nm, "размер переменной неизвестен"); return; }
        frame = alignUp(frame + t->size, t->align > 8 ? t->align : 8);
        i64 off = -frame;
        declare(*nm, t, false)->off = off;
        if (accept('=')) {
            if (t->k == TY_ARR || t->k == TY_STRUCT) zeroLocal(off, t->size);
            initializer(t, off, false);
        }
    } while (accept(',') && !err);
    expect(';', "';' после объявления");
}

// --- Операторы ---
Loop* C::newLoop(bool isSwitch) {
    Loop* l = static_cast<Loop*>(a.alloc(sizeof(Loop)));
    if (!l) { err = true; static Loop dummy; return &dummy; }
    l->breaks = static_cast<u32*>(a.alloc(sizeof(u32) * Loop::CAP));
    l->conts = static_cast<u32*>(a.alloc(sizeof(u32) * Loop::CAP));
    if (isSwitch) {
        l->caseVal = static_cast<i64*>(a.alloc(sizeof(i64) * Loop::CAP));
        l->caseAt = static_cast<u32*>(a.alloc(sizeof(u32) * Loop::CAP));
    }
    l->isSwitch = isSwitch;
    l->outer = loop;
    loop = l;
    return l;
}

void C::endLoop(Loop* l, u32 contTarget) {
    for (int i = 0; i < l->nb; ++i) patch(l->breaks[i]);
    for (int i = 0; i < l->nc; ++i) patchTo(l->conts[i], contTarget);
    loop = l->outer;
}

void C::breakCont(bool isBreak) {
    Loop* l = loop;
    while (l && !isBreak && l->isSwitch) l = l->outer;
    if (!l) { error(isBreak ? "break вне цикла" : "continue вне цикла"); return; }
    expect(';', "';'");
    u32 at = jmp();
    if (isBreak) { if (l->nb < Loop::CAP) l->breaks[l->nb++] = at; else error("слишком много break"); }
    else { if (l->nc < Loop::CAP) l->conts[l->nc++] = at; else error("слишком много continue"); }
}

void C::caseLabel(bool isDefault) {
    Loop* l = loop;
    while (l && !l->isSwitch) l = l->outer;
    if (!l) { error("case вне switch"); return; }
    if (isDefault) { l->hasDefault = true; l->defaultAt = here(); }
    else {
        i64 v = constExpr();
        if (l->ncase >= Loop::CAP) { error("слишком много case"); return; }
        l->caseVal[l->ncase] = v; l->caseAt[l->ncase++] = here();
    }
    expect(':', "':'");
}

void C::block() {
    enterScope();
    while (!is('}') && !is(TK_EOF) && !err) stmt();
    expect('}', "'}'");
    leaveScope();
}

void C::condJump(u32& falseFix) {
    Val v = rvalue(expr());
    if (!isScalar(v.t)) error("в условии нужно число или указатель");
    if (isFlt(v.t)) b3(0x48, 0xD1, 0xE0);  // shl rax, 1: -0.0 тоже ложь
    b3(0x48, 0x85, 0xC0);
    falseFix = jcc(0x84);
}

void C::ifStmt() {
    expect('(', "'(' после if");
    u32 toElse; condJump(toElse);
    expect(')', "')'");
    stmt();
    if (acceptWord("else")) { u32 toEnd = jmp(); patch(toElse); stmt(); patch(toEnd); }
    else patch(toElse);
}

void C::whileStmt() {
    u32 top = here();
    expect('(', "'(' после while");
    u32 toEnd; condJump(toEnd);
    expect(')', "')'");
    Loop* l = newLoop(false);
    stmt();
    jmpTo(top);
    patch(toEnd);
    endLoop(l, top);
}

void C::doStmt() {
    u32 top = here();
    Loop* l = newLoop(false);
    stmt();
    u32 cont = here();
    if (!acceptWord("while")) { error("ожидалось while после тела do"); return; }
    expect('(', "'('");
    Val v = rvalue(expr());
    (void)v;
    expect(')', "')'"); expect(';', "';'");
    b3(0x48, 0x85, 0xC0);
    patchTo(jcc(0x85), top);
    endLoop(l, cont);
}

void C::forStmt() {
    expect('(', "'(' после for");
    enterScope();
    if (isTypeStart()) localDecl();
    else { if (!is(';')) expr(); expect(';', "';'"); }
    u32 top = here(), toEnd = 0;
    bool hasCond = !is(';');
    if (hasCond) condJump(toEnd);
    expect(';', "';'");
    u32 toBody = jmp();
    u32 step = here();
    if (!is(')')) expr();
    expect(')', "')'");
    jmpTo(top);
    patch(toBody);
    Loop* l = newLoop(false);
    stmt();
    jmpTo(step);
    if (hasCond) patch(toEnd);
    endLoop(l, step);
    leaveScope();
}

void C::switchStmt() {
    expect('(', "'(' после switch");
    rvalue(expr());
    expect(')', "')'");
    frame += 8;
    i64 slot = -frame;
    b3(0x48, 0x89, 0x85); d32((u32)slot);       // mov [rbp+slot], rax
    u32 toDispatch = jmp();
    Loop* l = newLoop(true);
    stmt();
    u32 toEnd = jmp();
    patch(toDispatch);
    b3(0x48, 0x8B, 0x85); d32((u32)slot);       // mov rax, [rbp+slot]
    for (int i = 0; i < l->ncase; ++i) {
        movImm(l->caseVal[i]);
        b3(0x48, 0x89, 0xC7);                   // mov rdi, rax
        b3(0x48, 0x8B, 0x85); d32((u32)slot);
        b3(0x48, 0x39, 0xF8);
        patchTo(jcc(0x84), l->caseAt[i]);
    }
    if (l->hasDefault) patchTo(jmp(), l->defaultAt);
    patch(toEnd);
    endLoop(l, 0);
}

void C::returnStmt() {
    Type* rt = curFnT && curFnT->base ? curFnT->base : tInt;
    if (!is(';')) {
        Val v = rvalue(expr());
        if (rt->k == TY_STRUCT) {
            if (v.t != rt) { error("вернуть можно только структуру того же типа"); return; }
            // Копия в ячейку функции, наружу уходит её адрес.
            pushRax();
            addrOf(curRetBuf, true); b3(0x48, 0x89, 0xC7);     // mov rdi, rax
            b(0x58);                                            // pop rax
            memcpyRdiRax(rt->size);
        } else if (v.t->k == TY_STRUCT) { error("функция возвращает не структуру"); return; }
        else castTo(v.t, rt);
    }
    expect(';', "';' после return");
    epilogue();
}

void C::stmt() {
    if (err) return;
    if (accept('{')) { block(); return; }
    if (accept(';')) return;
    if (acceptWord("if")) { ifStmt(); return; }
    if (acceptWord("while")) { whileStmt(); return; }
    if (acceptWord("do")) { doStmt(); return; }
    if (acceptWord("for")) { forStmt(); return; }
    if (acceptWord("switch")) { switchStmt(); return; }
    if (acceptWord("case")) { caseLabel(false); return; }
    if (acceptWord("default")) { caseLabel(true); return; }
    if (acceptWord("return")) { returnStmt(); return; }
    if (acceptWord("break")) { breakCont(true); return; }
    if (acceptWord("continue")) { breakCont(false); return; }
    if (isWord("goto")) { error("goto не поддерживается: используйте break и функции"); return; }
    if (isTypeStart()) { localDecl(); return; }
    expr();
    expect(';', "';'");
}

// --- Функции и глобальные ---
void C::spill(int reg, i64 off) {
    static const u8 R[6] = { 0xBD, 0xB5, 0x95, 0x8D, 0x85, 0x8D };
    b(reg >= 4 ? 0x4C : 0x48); b2(0x89, R[reg]); d32((u32)off);
}

void C::function(Type* t, const Token& name, bool fromLib) {
    int fi = findFunc(name.s, name.len);
    if (fi >= 0 && funcs[fi].off >= 0) {
        if (fromLib || !funcs[fi].fromLib) { errorAt(name, "функция с таким именем уже описана"); return; }
    }
    fi = addFunc(name, t, fromLib);
    funcs[fi].t = t; funcs[fi].fromLib = fromLib; funcs[fi].off = here(); funcs[fi].line = name.line;
    curFnT = t;
    frame = 0;
    curRetBuf = -1;
    if (t->base && t->base->k == TY_STRUCT) {
        dataSize = alignUp(dataSize, t->base->align > 8 ? t->base->align : 8);
        curRetBuf = dataSize;
        dataSize += t->base->size;
    }
    enterScope();
    u32 frameFix = 0;
    prologue(frameFix);
    int k = 0;
    if (t->variadic) {
        frame = VA_FRAME;
        for (int r = 0; r < 6; ++r) spill(r, -VA_FRAME + 8 * r);
        // Аргументы из стека (если их было больше шести) встают сразу за регистровыми.
        for (int j = 0; j < MAX_ARGS - 6; ++j) {
            b3(0x48, 0x8B, 0x85); d32((u32)(16 + 8 * j));
            b3(0x48, 0x89, 0x85); d32((u32)(-VA_FRAME + 48 + 8 * j));
        }
    }
    // Сначала все регистры в стек: копирование структур ниже портит rdi, rsi и rcx.
    i64 offs[MAX_ARGS + 1];
    for (Member* m = t->mem; m; m = m->next, ++k) {
        i64 off;
        if (t->variadic) off = -VA_FRAME + 8 * k;
        else if (k >= 6) off = 16 + 8 * (k - 6);
        else { frame += 8; off = -frame; spill(k, off); }
        if (k <= MAX_ARGS) offs[k] = off;
    }
    k = 0;
    for (Member* m = t->mem; m; m = m->next, ++k) {
        i64 off = k <= MAX_ARGS ? offs[k] : 0;
        if (m->t->k == TY_STRUCT) {
            // Пришёл адрес: копируем структуру к себе, дальше работаем с копией.
            frame = alignUp(frame + m->t->size, m->t->align > 8 ? m->t->align : 8);
            i64 copy = -frame;
            b3(0x48, 0x8B, 0x85); d32((u32)off);            // mov rax, [rbp+off]
            b3(0x48, 0x8D, 0xBD); d32((u32)copy);           // lea rdi, [rbp+copy]
            memcpyRdiRax(m->t->size);
            off = copy;
        }
        if (!m->name) continue;
        Token pn = name; pn.s = m->name; pn.len = m->len;
        Var* v = declare(pn, m->t, false);
        if (v) v->off = off;
    }
    nNamed = k;
    expect('{', "'{'");
    while (!is('}') && !is(TK_EOF) && !err) stmt();
    expect('}', "'}' в конце функции");
    b2(0x31, 0xC0);
    epilogue();
    if (!mute) code.put32(frameFix, (u32)alignUp(frame, 16));
    leaveScope();
    curFnT = nullptr;
}

void C::globalVar(Type* t, const Token& name) {
    if (t->k == TY_ARR && t->len < 0 && is('=')) { ++pos; int n = initCount(); --pos; t = arrayOf(t->base, n); }
    if (!t->complete || t->k == TY_VOID) { errorAt(name, "размер переменной неизвестен"); return; }
    Var* old = findVar(name);
    Var* v = old && old->global && !old->isTypedef && !old->isEnum ? old : nullptr;
    if (!v) {
        dataSize = alignUp(dataSize, t->align > 8 ? t->align : 8);
        v = declare(name, t, true);
        if (!v) return;
        v->off = dataSize;
        dataSize += t->size;
    }
    if (!accept('=')) return;
    // Начальное значение считает маленький кусок кода, его зовут до main.
    if (nthunks == capThunks) {
        int nc = capThunks ? capThunks * 2 : 64;
        u32* nt = static_cast<u32*>(a.alloc(sizeof(u32) * (u64)nc));
        if (!nt) { err = true; return; }
        if (thunks) memcpy(nt, thunks, sizeof(u32) * (u64)nthunks);
        thunks = nt; capThunks = nc;
    }
    thunks[nthunks++] = here();
    initializer(v->t, v->off, true);
    b(0xC3);
}

void C::program() {
    while (!is(TK_EOF) && !err) {
        if (accept(';')) continue;
        bool lib = cur().lib;
        bool td = false;
        Type* base = declSpec(&td, nullptr);
        if (accept(';')) continue;
        bool body = false;
        do {
            const Token* nm = nullptr;
            Type* t = declarator(base, &nm);
            if (!nm) { error("ожидалось имя"); return; }
            if (td) { Var* v = declare(*nm, t, true); if (v) v->isTypedef = true; continue; }
            if (t->k == TY_FUNC) {
                if (is('{')) { function(t, *nm, lib); body = true; break; }
                int fi = addFunc(*nm, t, lib);
                if (funcs[fi].off < 0) funcs[fi].fromLib = lib;
                continue;
            }
            globalVar(t, *nm);
        } while (accept(',') && !err);
        if (!body) expect(';', "';'");
    }
}
}
