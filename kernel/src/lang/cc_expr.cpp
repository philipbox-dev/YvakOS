// ЫвакОС - ЫвакCC: выражения (см. cc_impl.hpp). Код пишется по ходу разбора:
// результат в rax, левый операнд на время правого уходит в стек.
#include "cc_impl.hpp"
#include "../lib/string.h"

namespace yvak::cc {
namespace {
// Приоритеты двуместных операций, как в стандарте Си.
int precOf(int k) {
    switch (k) {
        case TK_OROR: return 1; case TK_ANDAND: return 2;
        case '|': return 3; case '^': return 4; case '&': return 5;
        case TK_EQ: case TK_NE: return 6;
        case '<': case '>': case TK_LE: case TK_GE: return 7;
        case TK_SHL: case TK_SHR: return 8;
        case '+': case '-': return 9;
        case '*': case '/': case '%': return 10;
        default: return 0;
    }
}

int compoundOp(int k) {
    switch (k) {
        case TK_ADDA: return '+'; case TK_SUBA: return '-'; case TK_MULA: return '*';
        case TK_DIVA: return '/'; case TK_MODA: return '%'; case TK_ANDA: return '&';
        case TK_ORA: return '|'; case TK_XORA: return '^'; case TK_SHLA: return TK_SHL; case TK_SHRA: return TK_SHR;
        default: return 0;
    }
}
}

Val C::rvalue(Val v) {
    if (!v.lval) return v;
    if (v.t->k == TY_ARR) return { ptrTo(v.t->base), false };
    if (v.t->k == TY_STRUCT) return { v.t, false };
    if (v.t->k == TY_FUNC) return { ptrTo(v.t), false };   // имя функции - её адрес, он уже в rax
    load(v.t);
    return { v.t, false };
}

Val C::expr() {
    Val v = assign();
    while (accept(',')) v = assign();
    return v;
}

Val C::assign() {
    Val l = ternary();
    int op = cur().k;
    if (op != '=' && !compoundOp(op)) return l;
    if (!l.lval || l.t->k == TY_ARR) { error("слева от присваивания должна быть переменная"); return l; }
    ++pos;
    if (op != '=') { compound(l, compoundOp(op)); return { l.t, false }; }
    pushRax();
    Val r = rvalue(assign());
    if (l.t->k == TY_STRUCT) {
        if (r.t != l.t) error("присваивать можно только структуру того же типа");
        popRdi();
        memcpyRdiRax(l.t->size);
        return { l.t, false };
    }
    if (isPtr(l.t) && isInt(r.t) == false && !isPtr(r.t)) error("несовместимые типы при присваивании");
    castTo(r.t, l.t);
    popRdi();
    store(l.t);
    return { l.t, false };
}

void C::compound(Val l, int op) {
    pushRax();              // адрес
    load(l.t);
    pushRax();              // старое значение
    Val r = rvalue(assign());
    b3(0x48, 0x89, 0xC7);   // mov rdi, rax
    b(0x58);                // pop rax
    Val res = arithOp(op, { l.t, false }, r, tk[pos].line);
    castTo(res.t, l.t);
    popRdi();
    store(l.t);
}

Val C::ternary() {
    Val c = binary(1);
    if (!accept('?')) return c;
    if (isFlt(rvalue(c).t)) b3(0x48, 0xD1, 0xE0);   // shl rax, 1: -0.0 тоже ложь
    b3(0x48, 0x85, 0xC0);
    // Если хоть одна ветка дробная, обе приводятся к double: типы узнаём холостым проходом.
    bool flt = false;
    {
        int save = pos;
        bool was = mute;
        mute = true;
        Type* tx = expr().t;
        if (accept(':')) flt = isFlt(tx) || isFlt(ternary().t);
        mute = was;
        pos = save;
    }
    u32 toElse = jcc(0x84);
    Val x = rvalue(expr());
    if (flt) castTo(x.t, tDouble);
    expect(':', "':' в условном выражении");
    u32 toEnd = jmp();
    patch(toElse);
    Val y = rvalue(ternary());
    if (flt) castTo(y.t, tDouble);
    patch(toEnd);
    if (flt) return { tDouble, false };
    if (isPtr(x.t)) return x;
    if (isPtr(y.t)) return y;
    if (x.t->k == TY_VOID) return x;
    return { arith(x.t, y.t), false };
}

Val C::binary(int minPrec) {
    Val l = unary();
    for (;;) {
        int op = cur().k, p = precOf(op);
        if (!p || p < minPrec) return l;
        int line = cur().line;
        ++pos;
        if (op == TK_ANDAND || op == TK_OROR) {
            rvalue(l);
            b3(0x48, 0x85, 0xC0);
            u32 shortcut = jcc(op == TK_ANDAND ? 0x84 : 0x85);
            rvalue(binary(p + 1));
            b3(0x48, 0x85, 0xC0);
            b3(0x0F, 0x95, 0xC0); b3(0x0F, 0xB6, 0xC0);         // setne al; movzx eax, al
            u32 done = jmp();
            patch(shortcut);
            movImm(op == TK_ANDAND ? 0 : 1);
            patch(done);
            l = { tInt, false };
            continue;
        }
        l = rvalue(l);
        pushRax();
        Val r = rvalue(binary(p + 1));
        b3(0x48, 0x89, 0xC7);   // mov rdi, rax
        b(0x58);                // pop rax
        l = arithOp(op, l, r, line);
    }
}

// rax = rax op rdi
// Слева в rax, справа в rdi, как у целых. Целую сторону переводим в double.
Val C::floatOp(int op, Val l, Val r, bool cmp) {
    if (isFlt(l.t)) { b(0x66); b(0x48); b3(0x0F, 0x6E, 0xC0); }        // movq xmm0, rax
    else if (isInt(l.t)) { b(0xF2); b(0x48); b3(0x0F, 0x2A, 0xC0); }  // cvtsi2sd xmm0, rax
    else { error("с дробным числом можно только числа"); return { tDouble, false }; }
    if (isFlt(r.t)) { b(0x66); b(0x48); b3(0x0F, 0x6E, 0xCF); }        // movq xmm1, rdi
    else if (isInt(r.t)) { b(0xF2); b(0x48); b3(0x0F, 0x2A, 0xCF); }  // cvtsi2sd xmm1, rdi
    else { error("с дробным числом можно только числа"); return { tDouble, false }; }
    if (cmp) {
        u8 cc = 0;
        switch (op) {
            case TK_EQ: cc = 0x94; break; case TK_NE: cc = 0x95; break;
            case '<': cc = 0x92; break; case TK_GE: cc = 0x93; break;
            case TK_LE: cc = 0x96; break; case '>': cc = 0x97; break;
        }
        b(0x66); b3(0x0F, 0x2E, 0xC1);                  // ucomisd xmm0, xmm1
        b3(0x0F, cc, 0xC0); b3(0x0F, 0xB6, 0xC0);
        return { tInt, false };
    }
    u8 opc = 0;
    switch (op) {
        case '+': opc = 0x58; break; case '-': opc = 0x5C; break;
        case '*': opc = 0x59; break; case '/': opc = 0x5E; break;
        default: error("у дробных чисел есть только + - * / и сравнения"); return { tDouble, false };
    }
    b(0xF2); b3(0x0F, opc, 0xC1);                       // op xmm0, xmm1
    b(0x66); b(0x48); b3(0x0F, 0x7E, 0xC0);             // movq rax, xmm0
    return { tDouble, false };
}

Val C::arithOp(int op, Val l, Val r, int line) {
    (void)line;
    bool lp = isPtr(l.t), rp = isPtr(r.t);
    if ((op == '+' || op == '-') && (lp || rp)) {
        if (op == '+' && rp && !lp) { b2(0x48, 0x97); Type* t = l.t; l.t = r.t; r.t = t; lp = true; rp = false; }   // xchg rax, rdi
        int sz = l.t->base ? l.t->base->size : 1;
        if (lp && rp) {
            if (op != '-') { error("указатели нельзя складывать"); return l; }
            b3(0x48, 0x29, 0xF8);
            if (sz > 1) { b3(0x48, 0xC7, 0xC7); d32((u32)sz); b2(0x48, 0x99); b3(0x48, 0xF7, 0xFF); }
            return { tLong, false };
        }
        if (sz > 1) { b3(0x48, 0x69, 0xFF); d32((u32)sz); }    // imul rdi, rdi, sz
        b3(0x48, op == '+' ? 0x01 : 0x29, 0xF8);
        return { l.t->k == TY_ARR ? ptrTo(l.t->base) : l.t, false };
    }
    bool cmp = op == TK_EQ || op == TK_NE || op == '<' || op == '>' || op == TK_LE || op == TK_GE;
    if (isFlt(l.t) || isFlt(r.t)) return floatOp(op, l, r, cmp);
    if (!cmp && (!isInt(l.t) || !isInt(r.t))) { error("эта операция только для чисел"); return { tInt, false }; }
    if (!lp && !rp && (!isScalar(l.t) || !isScalar(r.t))) { error("эта операция только для чисел и указателей"); return { tInt, false }; }
    Type* t = lp || rp ? tULong : arith(l.t, r.t);
    bool uns = t->uns;
    switch (op) {
        case '+': b3(0x48, 0x01, 0xF8); break;
        case '-': b3(0x48, 0x29, 0xF8); break;
        case '*': b(0x48); b3(0x0F, 0xAF, 0xC7); break;
        case '/': case '%':
            if (uns) { b2(0x31, 0xD2); b3(0x48, 0xF7, 0xF7); } else { b2(0x48, 0x99); b3(0x48, 0xF7, 0xFF); }
            if (op == '%') b3(0x48, 0x89, 0xD0);    // mov rax, rdx
            break;
        case '&': b3(0x48, 0x21, 0xF8); break;
        case '|': b3(0x48, 0x09, 0xF8); break;
        case '^': b3(0x48, 0x31, 0xF8); break;
        case TK_SHL: case TK_SHR:
            b3(0x48, 0x89, 0xF9);                   // mov rcx, rdi
            b3(0x48, 0xD3, op == TK_SHL ? 0xE0 : l.t->uns ? 0xE8 : 0xF8);
            t = l.t->size == 8 ? l.t : (l.t->uns ? tUInt : tInt);
            castTo(tLong, t);
            return { t, false };
        default: {
            u8 cc = 0;
            switch (op) {
                case TK_EQ: cc = 0x94; break; case TK_NE: cc = 0x95; break;
                case '<': cc = uns ? 0x92 : 0x9C; break; case TK_GE: cc = uns ? 0x93 : 0x9D; break;
                case TK_LE: cc = uns ? 0x96 : 0x9E; break; case '>': cc = uns ? 0x97 : 0x9F; break;
            }
            b3(0x48, 0x39, 0xF8);
            b3(0x0F, cc, 0xC0); b3(0x0F, 0xB6, 0xC0);
            return { tInt, false };
        }
    }
    castTo(tLong, t);       // int остаётся 32-битным, как привыкли программы на Си
    return { t, false };
}

void C::incDec(Val v, int delta, bool post) {
    if (!v.lval || !isScalar(v.t)) { error("++ и -- только для переменных-чисел и указателей"); return; }
    if (isFlt(v.t)) {
        pushRax();
        load(v.t);
        b3(0x48, 0x89, 0xC6);                   // mov rsi, rax (старое)
        b(0x66); b(0x48); b3(0x0F, 0x6E, 0xC0); // movq xmm0, rax
        movImm(delta > 0 ? 0x3FF0000000000000ll : (i64)0xBFF0000000000000ull);
        b(0x66); b(0x48); b3(0x0F, 0x6E, 0xC8); // movq xmm1, rax
        b(0xF2); b3(0x0F, 0x58, 0xC1);          // addsd xmm0, xmm1
        b(0x66); b(0x48); b3(0x0F, 0x7E, 0xC0); // movq rax, xmm0
        popRdi();
        store(v.t);
        if (post) b3(0x48, 0x89, 0xF0);
        return;
    }
    int step = v.t->k == TY_PTR ? delta * (v.t->base->size ? v.t->base->size : 1) : delta;
    pushRax();
    load(v.t);
    b3(0x48, 0x89, 0xC6);                   // mov rsi, rax (старое)
    b2(0x48, 0x05); d32((u32)step);         // add rax, step
    castTo(tLong, v.t);
    popRdi();
    store(v.t);
    if (post) b3(0x48, 0x89, 0xF0);         // mov rax, rsi
}

Type* C::exprType(bool assignOnly) {
    bool was = mute;
    mute = true;
    Val v = assignOnly ? unary() : expr();
    mute = was;
    return v.t;
}

Val C::unary() {
    const Token& t = cur();
    if (accept('+')) return rvalue(unary());
    if (accept('-')) { Val v = rvalue(unary()); if (isFlt(v.t)) { b(0x48); b3(0x0F, 0xBA, 0xF8); b(0x3F); return { tDouble, false }; } b3(0x48, 0xF7, 0xD8); Type* r = isInt(v.t) ? arith(v.t, tInt) : tInt; castTo(tLong, r); return { r, false }; }
    if (accept('!')) { if (isFlt(rvalue(unary()).t)) b3(0x48, 0xD1, 0xE0); b3(0x48, 0x85, 0xC0); b3(0x0F, 0x94, 0xC0); b3(0x0F, 0xB6, 0xC0); return { tInt, false }; }
    if (accept('~')) { Val v = rvalue(unary()); b3(0x48, 0xF7, 0xD0); return { isInt(v.t) ? arith(v.t, tInt) : tInt, false }; }
    if (accept('&')) {
        Val v = unary();
        if (!v.lval) { errorAt(t, "адрес можно взять только у переменной"); return v; }
        return { ptrTo(v.t), false };
    }
    if (accept('*')) {
        Val v = rvalue(unary());
        if (!isPtr(v.t) || !v.t->base) { errorAt(t, "разыменовать можно только указатель"); return { tInt, false }; }
        if (v.t->base->k == TY_VOID) { errorAt(t, "нельзя разыменовать void*"); return { tInt, false }; }
        return { v.t->base, true };
    }
    if (accept(TK_INC)) { Val v = unary(); incDec(v, 1, false); return { v.t, false }; }
    if (accept(TK_DEC)) { Val v = unary(); incDec(v, -1, false); return { v.t, false }; }
    if (acceptWord("sizeof")) {
        Type* ty;
        if (is('(') && (++pos, isTypeStart())) { ty = typeName(); expect(')', "')'"); }
        else { if (tk[pos - 1].k == '(') --pos; ty = exprType(true); }
        if (!ty->complete && ty->k != TY_FUNC) errorAt(t, "размер этого типа неизвестен");
        movImm(ty->size);
        return { tULong, false };
    }
    if (is('(')) {
        int save = pos;
        ++pos;
        if (isTypeStart()) {
            Type* ty = typeName();
            expect(')', "')' после типа");
            Val v = rvalue(unary());
            castTo(v.t, ty);
            return { ty, false };
        }
        pos = save;
    }
    return postfix(primary());
}

Val C::postfix(Val v) {
    for (;;) {
        bool fn = v.t->k == TY_FUNC || (v.t->k == TY_PTR && v.t->base && v.t->base->k == TY_FUNC);
        if (fn && is('(')) { v = callPtr(rvalue(v)); continue; }
        if (accept('[')) {
            Val base = rvalue(v);
            if (!isPtr(base.t)) { error("[] только у массива или указателя"); return v; }
            pushRax();
            Val idx = rvalue(expr());
            expect(']', "']'");
            if (!isInt(idx.t)) error("индекс должен быть числом");
            b3(0x48, 0x89, 0xC7);
            b(0x58);
            int sz = base.t->base->size;
            if (sz > 1) { b3(0x48, 0x69, 0xFF); d32((u32)sz); }
            b3(0x48, 0x01, 0xF8);
            v = { base.t->base, true };
            continue;
        }
        if (is('.') || is(TK_ARROW)) {
            bool arrow = is(TK_ARROW);
            ++pos;
            if (arrow) { v = rvalue(v); if (v.t->k != TY_PTR || !v.t->base) { error("-> только у указателя на структуру"); return v; } v = { v.t->base, true }; }
            if (v.t->k != TY_STRUCT || !v.lval) { error("поле есть только у структуры"); return v; }
            if (!is(TK_ID)) { error("ожидалось имя поля"); return v; }
            const Token& f = cur(); ++pos;
            Member* m = v.t->mem;
            while (m && !(m->len == f.len && !memcmp(m->name, f.s, (u64)f.len))) m = m->next;
            if (!m) { errorAt(f, "в структуре нет такого поля"); return v; }
            if (m->off) { b2(0x48, 0x05); d32((u32)m->off); }
            v = { m->t, true };
            continue;
        }
        if (accept(TK_INC)) { incDec(v, 1, true); v = { v.t, false }; continue; }
        if (accept(TK_DEC)) { incDec(v, -1, true); v = { v.t, false }; continue; }
        return v;
    }
}

Val C::primary() {
    const Token& t = cur();
    if (accept('(')) { Val v = expr(); expect(')', "')'"); return v; }
    if (t.k == TK_NUM) {
        ++pos;
        movImm(t.val);
        if (t.flt) return { tDouble, false };
        return { t.lng ? (t.uns ? tULong : tLong) : (t.uns ? tUInt : tInt), false };
    }
    if (t.k == TK_STR) {
        u32 at = rodata.len;
        while (is(TK_STR)) { const Token& s = cur(); for (int i = 0; i < s.slen; ++i) rodata.push((u8)s.str[i]); ++pos; }
        rodata.push(0);
        leaRip(FIX_RODATA, at);
        return { ptrTo(tChar), false };
    }
    if (t.k != TK_ID) { error("ожидалось выражение"); ++pos; return { tInt, false }; }
    ++pos;
    Var* v = findVar(t);
    // Переменная с указателем на функцию вызывается в postfix, а не как имя функции.
    if (is('(') && (!v || v->isTypedef || v->isEnum)) return call(t);
    if (!v || v->isTypedef) {
        int fi = findFunc(t.s, t.len);
        if (fi >= 0) {
            // Адрес функции: lea rax, [rip+функция], та же поправка rel32, что у call.
            funcs[fi].used = true;
            b3(0x48, 0x8D, 0x05); addFix(FIX_CALL, fi); d32(0);
            return { funcs[fi].t, true };
        }
        errorAt(t, "неизвестное имя: объявите переменную перед использованием");
        return { tInt, false };
    }
    if (v->isEnum) { movImm(v->enumVal); return { tInt, false }; }
    if (v->global) leaRip(FIX_DATA, v->off);
    else leaLocal(v->off);
    return { v->t, true };
}

Val C::call(const Token& name) {
    bool handled = false;
    Val r = builtin(name, handled);
    if (handled) return r;
    int fi = findFunc(name.s, name.len);
    if (fi < 0) {
        // Как в старом Си: функцию можно вызвать до её описания, она int и берёт что дадут.
        Type* ft = funcType(tInt);
        ft->variadic = true;
        fi = addFunc(name, ft, name.lib);
        funcs[fi].line = name.line;
    }
    funcs[fi].used = true;
    Type* ft = funcs[fi].t;
    expect('(', "'('");
    int n = 0;
    Member* param = ft->mem;
    while (!is(')') && !err) {
        Val v = rvalue(assign());
        if (v.t->k == TY_STRUCT || (param && param->t->k == TY_STRUCT)) structArg(v, param);
        else if (param) castTo(v.t, param->t);
        if (param) param = param->next;
        pushRax();
        ++n;
        if (!accept(',')) break;
    }
    expect(')', "')' после аргументов");
    if (n > MAX_ARGS) { errorAt(name, "больше шестнадцати аргументов нельзя"); return { tInt, false }; }
    if (!ft->variadic && n != ft->len) { errorAt(name, "неверное число аргументов"); return { tInt, false }; }
    argsToRegs(n);
    b2(0x31, 0xC0);         // xor eax, eax: как у вариативных функций в SysV
    callFunc(fi);
    if (n) { b3(0x48, 0x81, 0xC4); d32((u32)(8 * n)); }    // add rsp, 8n
    if (ft->base && ft->base->k == TY_STRUCT) return structResult(ft->base);
    return { ft->base ? ft->base : tInt, false };
}

// Вызов через указатель: адрес функции в rax. Он ложится на стек под аргументы, перед
// вызовом уходит в r11.
Val C::callPtr(Val callee) {
    Type* ft = callee.t->base;
    pushRax();
    expect('(', "'('");
    int n = 0;
    Member* param = ft->mem;
    while (!is(')') && !err) {
        Val v = rvalue(assign());
        if (v.t->k == TY_STRUCT || (param && param->t->k == TY_STRUCT)) structArg(v, param);
        else if (param) castTo(v.t, param->t);
        if (param) param = param->next;
        pushRax();
        ++n;
        if (!accept(',')) break;
    }
    expect(')', "')' после аргументов");
    if (n > MAX_ARGS) { error("больше шестнадцати аргументов нельзя"); return { tInt, false }; }
    if (!ft->variadic && ft->mem && n != ft->len) { error("неверное число аргументов"); return { tInt, false }; }
    b(0x4C); b3(0x8B, 0x9C, 0x24); d32((u32)(8 * n));   // mov r11, [rsp+8n]
    argsToRegs(n);
    b2(0x31, 0xC0);                                     // xor eax, eax
    b3(0x41, 0xFF, 0xD3);                               // call r11
    b3(0x48, 0x81, 0xC4); d32((u32)(8 * (n + 1)));      // add rsp, 8(n+1)
    if (ft->base && ft->base->k == TY_STRUCT) return structResult(ft->base);
    return { ft->base ? ft->base : tInt, false };
}

// Структура по значению идёт адресом, а копию делает сама вызванная функция при входе.
// Так передаются и структуры, которые вернула другая функция: они уже лежат во временной
// ячейке вызывающего (structResult), поэтому две такие в одном вызове не путаются.
void C::structArg(Val v, Member* param) {
    if (v.t->k != TY_STRUCT) { error("здесь нужна структура"); return; }
    if (param && param->t != v.t) error("структура другого типа");
}

// Вызванная функция вернула адрес своей ячейки для результата. Сразу копируем во
// временную ячейку здесь: следующий вызов той же функции ячейку перезапишет.
Val C::structResult(Type* t) {
    i64 a = t->align > 8 ? t->align : 8;
    frame = (frame + t->size + a - 1) / a * a;
    i64 off = -frame;
    b3(0x48, 0x8D, 0xBD); d32((u32)off);                // lea rdi, [rbp+off]
    memcpyRdiRax(t->size);                              // rax = rdi
    return { t, true };
}

// Аргументы лежат в стеке в порядке вызова (первый глубже всех). Первые шесть уходят в
// регистры, остальные переворачиваются на месте: по SysV седьмой должен быть ближе всех.
void C::argsToRegs(int n) {
    int m = n > 6 ? n - 6 : 0;
    for (int k = 0; k < m / 2; ++k) {
        u32 x = (u32)(8 * k), y = (u32)(8 * (m - 1 - k));
        b(0x48); b3(0x8B, 0x84, 0x24); d32(x);     // mov rax, [rsp+x]
        b(0x48); b3(0x8B, 0xBC, 0x24); d32(y);     // mov rdi, [rsp+y]
        b(0x48); b3(0x89, 0xBC, 0x24); d32(x);
        b(0x48); b3(0x89, 0x84, 0x24); d32(y);
    }
    static const u8 R[6] = { 0xBC, 0xB4, 0x94, 0x8C, 0x84, 0x8C };
    int regs = n < 6 ? n : 6;
    for (int i = regs - 1; i >= 0; --i) {
        b(i >= 4 ? 0x4C : 0x48); b3(0x8B, R[i], 0x24);
        d32((u32)(8 * (m + regs - 1 - i)));
    }
}

// Встроенные: системный вызов, доступ к вариативным аргументам и к куче.
Val C::builtin(const Token& name, bool& handled) {
    auto named = [&](const char* s) { int l = (int)strlen(s); return name.len == l && !memcmp(name.s, s, (u64)l); };
    handled = true;
    if (named("__syscall")) {
        expect('(', "'('");
        int n = 0;
        while (!is(')') && !err) { rvalue(assign()); pushRax(); ++n; if (!accept(',')) break; }
        expect(')', "')'");
        if (n != 6) { errorAt(name, "__syscall принимает ровно шесть чисел"); return { tLong, false }; }
        syscall(n);
        return { tLong, false };
    }
    if (named("__sqrt")) {
        expect('(', "'('");
        Val v = rvalue(assign());
        castTo(v.t, tDouble);
        expect(')', "')'");
        b(0x66); b(0x48); b3(0x0F, 0x6E, 0xC0);     // movq xmm0, rax
        b(0xF2); b3(0x0F, 0x51, 0xC0);              // sqrtsd xmm0, xmm0
        b(0x66); b(0x48); b3(0x0F, 0x7E, 0xC0);     // movq rax, xmm0
        return { tDouble, false };
    }
    if (named("__va_start")) {
        expect('(', "'('"); expect(')', "')'");
        if (!curFnT || !curFnT->variadic) { errorAt(name, "__va_start только в функции с ..."); return { tLong, false }; }
        leaLocal(-VA_FRAME + 8 * nNamed);
        return { ptrTo(tLong), false };
    }
    if (named("__heap_start") || named("__heap_end")) {
        expect('(', "'('"); expect(')', "')'");
        leaRip(FIX_HEAP, named("__heap_end") ? 1 : 0);
        return { ptrTo(tChar), false };
    }
    handled = false;
    return { tInt, false };
}

// --- Константные выражения: размеры массивов, case, enum, глобальные числа. ---
namespace {
struct ConstEval {
    C& c;
    i64 prim() {
        const Token& t = c.cur();
        if (c.accept('(')) {
            if (c.isTypeStart()) { c.typeName(); c.expect(')', "')'"); return unary(); }
            i64 v = ternary(); c.expect(')', "')'"); return v;
        }
        if (t.k == TK_NUM) { ++c.pos; return t.val; }
        if (t.k == TK_ID) {
            if (c.acceptWord("sizeof")) {
                c.expect('(', "'('");
                Type* ty = c.isTypeStart() ? c.typeName() : c.exprType(false);
                c.expect(')', "')'");
                return ty->size;
            }
            Var* v = c.findVar(t);
            ++c.pos;
            if (v && v->isEnum) return v->enumVal;
            c.errorAt(t, "здесь нужно постоянное число");
            return 0;
        }
        c.error("здесь нужно постоянное число");
        ++c.pos;
        return 0;
    }
    i64 unary() {
        if (c.accept('-')) return -unary();
        if (c.accept('+')) return unary();
        if (c.accept('!')) return !unary();
        if (c.accept('~')) return ~unary();
        return prim();
    }
    i64 bin(int minPrec) {
        i64 l = unary();
        for (;;) {
            int op = c.cur().k, p = precOf(op);
            if (!p || p < minPrec) return l;
            ++c.pos;
            i64 r = bin(p + 1);
            switch (op) {
                case TK_OROR: l = l || r; break; case TK_ANDAND: l = l && r; break;
                case '|': l |= r; break; case '^': l ^= r; break; case '&': l &= r; break;
                case TK_EQ: l = l == r; break; case TK_NE: l = l != r; break;
                case '<': l = l < r; break; case '>': l = l > r; break; case TK_LE: l = l <= r; break; case TK_GE: l = l >= r; break;
                case TK_SHL: l <<= r; break; case TK_SHR: l >>= r; break;
                case '+': l += r; break; case '-': l -= r; break; case '*': l *= r; break;
                case '/': if (!r) { c.error("деление на ноль"); return 0; } l /= r; break;
                case '%': if (!r) { c.error("деление на ноль"); return 0; } l %= r; break;
            }
        }
    }
    i64 ternary() {
        i64 v = bin(1);
        if (!c.accept('?')) return v;
        i64 x = ternary(); c.expect(':', "':'"); i64 y = ternary();
        return v ? x : y;
    }
};
}

i64 C::constExpr() { ConstEval e{ *this }; return e.ternary(); }
}
