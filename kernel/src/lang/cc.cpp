// ЫвакОС - ЫвакCC: реализация (см. cc.hpp).
// Стадия 1: func main() { intrinsic(лит,...); ... }
// Стадия 2: + локальные переменные, полные выражения (стековая машина).
//
// Формат вывода - плоский бинарник (как объекты userland/*.c после objcopy -O
// binary): без ELF-заголовков и таблицы релокаций, process::launch() просто
// копирует байты по адресу слота. Значит кодогенерация обязана использовать
// ТОЛЬКО самоотносительные кодировки (rel32 для call/jmp, RIP-relative lea для
// данных) - никаких абсолютных адресов, иначе код не переживёт копирование по
// другому базовому адресу. Layout: [_start][main][rodata со строками].
//
// Синтаксис syscall'ов - как userland/yvakos.h; номера/регистры - как в
// kernel/src/syscall.cpp (rax=номер, rdi/rsi/rdx/r10/r8=аргументы, int $0x80).
#include "cc.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"

namespace yvak::cc {

namespace {

// ---- растущий байтовый буфер (тот же паттерн, что Buf в lang/script.cpp) ----
struct Buf {
    u8* d = nullptr; u32 len = 0; u32 cap = 0;
    void push(u8 b) {
        if (len >= cap) {
            u32 nc = cap ? cap * 2 : 64;
            u8* nd = static_cast<u8*>(heap::kmalloc(nc));
            if (d) { memcpy(nd, d, len); heap::kfree(d); }
            d = nd; cap = nc;
        }
        d[len++] = b;
    }
    void push32(u32 v) { push((u8)(v & 0xFF)); push((u8)((v >> 8) & 0xFF)); push((u8)((v >> 16) & 0xFF)); push((u8)((v >> 24) & 0xFF)); }
    void free() { if (d) heap::kfree(d); d = nullptr; len = cap = 0; }
};

// ---- лексер ----
bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isHex(char c)   { return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
bool isAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
bool isAlnum(char c) { return isAlpha(c) || isDigit(c); }

enum TokType : u8 {
    TK_EOF, TK_IDENT, TK_NUM, TK_STR, TK_LPAREN, TK_RPAREN, TK_LBRACE, TK_RBRACE,
    TK_SEMI, TK_COMMA, TK_ERR,
    TK_PLUS, TK_MINUS, TK_STAR, TK_SLASH, TK_PERCENT,
    TK_ASSIGN, TK_EQ, TK_NE, TK_LT, TK_GT, TK_LE, TK_GE, TK_AND, TK_OR, TK_NOT,
};

constexpr int kStrCap = 256;
struct Token {
    TokType type = TK_EOF;
    const char* start = nullptr; int len = 0;
    i64 num = 0;
    char strbuf[kStrCap]; int strlen = 0;
};

struct Lexer {
    const char* p = nullptr;

    void skipWs() {
        for (;;) {
            while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
            if (p[0] == '/' && p[1] == '/') { while (*p && *p != '\n') ++p; continue; }
            break;
        }
    }

    Token next() {
        skipWs();
        Token t; t.start = p;
        char c = *p;
        if (!c) { t.type = TK_EOF; return t; }
        if (isAlpha(c)) {
            const char* s = p; while (isAlnum(*p)) ++p;
            t.type = TK_IDENT; t.len = (int)(p - s); return t;
        }
        if (isDigit(c)) {
            const char* s = p; i64 v = 0;
            if (c == '0' && (p[1] == 'x' || p[1] == 'X')) {
                p += 2;
                while (isHex(*p)) { char h = *p; int d = isDigit(h) ? h - '0' : 10 + ((h | 0x20) - 'a'); v = v * 16 + d; ++p; }
            } else {
                while (isDigit(*p)) { v = v * 10 + (*p - '0'); ++p; }
            }
            t.type = TK_NUM; t.num = v; t.len = (int)(p - s); return t;
        }
        if (c == '"') {
            ++p; int n = 0;
            while (*p && *p != '"' && n < kStrCap - 1) {
                char ch = *p;
                if (ch == '\\' && p[1]) {
                    ++p; char e = *p;
                    if (e == 'n') ch = '\n'; else if (e == 't') ch = '\t';
                    else if (e == '"') ch = '"'; else if (e == '\\') ch = '\\'; else ch = e;
                }
                t.strbuf[n++] = ch; ++p;
            }
            if (*p == '"') ++p;
            t.strlen = n; t.type = TK_STR; return t;
        }
        ++p;
        switch (c) {
            case '(': t.type = TK_LPAREN; return t;
            case ')': t.type = TK_RPAREN; return t;
            case '{': t.type = TK_LBRACE; return t;
            case '}': t.type = TK_RBRACE; return t;
            case ';': t.type = TK_SEMI; return t;
            case ',': t.type = TK_COMMA; return t;
            case '+': t.type = TK_PLUS; return t;
            case '-': t.type = TK_MINUS; return t;
            case '*': t.type = TK_STAR; return t;
            case '/': t.type = TK_SLASH; return t;
            case '%': t.type = TK_PERCENT; return t;
            case '=': if (*p == '=') { ++p; t.type = TK_EQ; } else t.type = TK_ASSIGN; return t;
            case '!': if (*p == '=') { ++p; t.type = TK_NE; } else t.type = TK_NOT; return t;
            case '<': if (*p == '=') { ++p; t.type = TK_LE; } else t.type = TK_LT; return t;
            case '>': if (*p == '=') { ++p; t.type = TK_GE; } else t.type = TK_GT; return t;
            case '&': if (*p == '&') { ++p; t.type = TK_AND; } return t;
            case '|': if (*p == '|') { ++p; t.type = TK_OR; } return t;
        }
        t.type = TK_ERR; return t;
    }
};

// ---- регистры (номер ModRM/opcode-encoded, 0..15) ----
constexpr int RAX = 0, RCX = 1, RDX = 2, RBX = 3, RSP = 4, RBP = 5, RSI = 6, RDI = 7, R8 = 8, R10 = 10;

// Условия для setcc/переходов (индекс в таблицах ниже).
enum Cond { CC_E, CC_NE, CC_L, CC_GE, CC_LE, CC_G };

// ---- максимум локальных переменных: смещения должны влезать в disp8 (-128..127) ----
constexpr int kMaxLocals = 16;
constexpr int kFrameSize = kMaxLocals * 8;   // sub rsp, kFrameSize

// ---- компилятор: разбор + кодогенерация за один проход ----
struct Compiler {
    Lexer lex;
    Token cur;
    bool hadError = false;
    Out errOut = nullptr;

    Buf code;
    Buf rodata;

    struct StrFixup { u32 patchOffset; u32 strOffset; };
    StrFixup fixups[64]; int nFixups = 0;
    u32 callMainPatchOffset = 0;

    struct LocalVar { const char* name; int len; int offset; };
    LocalVar locals[kMaxLocals]; int nLocals = 0;

    // ---- стадия 4: пользовательские функции ----
    static constexpr int kMaxFuncs = 16;
    struct FuncSig { const char* name; int len; int paramCount; u32 codeOffset; bool defined; };
    FuncSig funcs[kMaxFuncs]; int nFuncs = 0;

    struct CallFixup { u32 patchOffset; int funcIndex; };
    CallFixup callFixups[64]; int nCallFixups = 0;

    void initLex(const char* src) { lex.p = src; advance(); }
    void advance() { cur = lex.next(); }

    void error(const char* msg) {
        if (hadError) return;
        hadError = true;
        if (errOut) errOut(msg);
    }
    bool match(TokType t) { if (cur.type == t) { advance(); return true; } return false; }

    static bool identEq(const Token& t, const char* s) {
        int i = 0;
        for (; s[i]; ++i) { if (i >= t.len || t.start[i] != s[i]) return false; }
        return i == t.len;
    }

    int findLocal(const Token& t) {
        for (int i = 0; i < nLocals; ++i) {
            if (locals[i].len == t.len) {
                bool eq = true;
                for (int k = 0; k < t.len; ++k) if (locals[i].name[k] != t.start[k]) { eq = false; break; }
                if (eq) return i;
            }
        }
        return -1;
    }

    int findFuncSig(const Token& t) {
        for (int i = 0; i < nFuncs; ++i) {
            if (funcs[i].len == t.len) {
                bool eq = true;
                for (int k = 0; k < t.len; ++k) if (funcs[i].name[k] != t.start[k]) { eq = false; break; }
                if (eq) return i;
            }
        }
        return -1;
    }
    static bool funcNameEq(const FuncSig& f, const char* s) {
        int i = 0;
        for (; s[i]; ++i) { if (i >= f.len || f.name[i] != s[i]) return false; }
        return i == f.len;
    }

    // ---- предпроход: собрать сигнатуры всех функций до генерации кода, чтобы
    // вызовы "вперёд" (функция A зовёт функцию B, объявленную ниже по файлу)
    // работали без отдельного forward-declare синтаксиса. Использует свой
    // независимый Lexer, не трогая lex/cur основного прохода. ----
    bool collectSignatures(const char* src) {
        Lexer L; L.p = src;
        Token t = L.next();
        while (t.type != TK_EOF) {
            if (!(t.type == TK_IDENT && identEq(t, "func"))) { error("ожидалось 'func'"); return false; }
            t = L.next();
            if (t.type != TK_IDENT) { error("ожидалось имя функции"); return false; }
            if (nFuncs >= kMaxFuncs) { error("слишком много функций"); return false; }
            Token nameTok = t;
            for (int i = 0; i < nFuncs; ++i) {
                if (funcs[i].len == nameTok.len) {
                    bool eq = true;
                    for (int k = 0; k < nameTok.len; ++k) if (funcs[i].name[k] != nameTok.start[k]) { eq = false; break; }
                    if (eq) { error("функция уже объявлена"); return false; }
                }
            }
            FuncSig& f = funcs[nFuncs++];
            f.name = nameTok.start; f.len = nameTok.len; f.paramCount = 0; f.codeOffset = 0; f.defined = false;

            t = L.next();
            if (t.type != TK_LPAREN) { error("ожидался '(' после имени функции"); return false; }
            t = L.next();
            int pc = 0;
            if (t.type != TK_RPAREN) {
                for (;;) {
                    if (!(t.type == TK_IDENT && identEq(t, "int"))) { error("ожидался тип параметра 'int'"); return false; }
                    t = L.next();
                    if (t.type != TK_IDENT) { error("ожидалось имя параметра"); return false; }
                    ++pc;
                    if (pc > 4) { error("максимум 4 параметра"); return false; }
                    t = L.next();
                    if (t.type == TK_COMMA) { t = L.next(); continue; }
                    break;
                }
            }
            funcs[nFuncs - 1].paramCount = pc;
            if (t.type != TK_RPAREN) { error("ожидался ')'"); return false; }
            t = L.next();
            if (t.type != TK_LBRACE) { error("ожидался '{'"); return false; }
            int depth = 1; t = L.next();
            while (depth > 0) {
                if (t.type == TK_EOF) { error("незакрытая '{'"); return false; }
                if (t.type == TK_LBRACE) ++depth;
                else if (t.type == TK_RBRACE) --depth;
                t = L.next();
            }
        }
        if (nFuncs == 0) { error("нужна хотя бы одна функция"); return false; }
        bool hasMain = false;
        for (int i = 0; i < nFuncs; ++i) {
            if (funcNameEq(funcs[i], "main")) {
                hasMain = true;
                if (funcs[i].paramCount != 0) { error("main() должна быть без параметров"); return false; }
            }
        }
        if (!hasMain) { error("нужна функция main()"); return false; }
        return true;
    }

    // ==== эмиттеры машинного кода ====
    static u8 rexRB(int reg, int rm) { return (u8)(0x48 | ((reg >= 8) ? 4 : 0) | ((rm >= 8) ? 1 : 0)); }
    static u8 modrmReg(int mod, int reg, int rm) { return (u8)((mod << 6) | ((reg & 7) << 3) | (rm & 7)); }

    void pushReg(int reg) { if (reg >= 8) code.push(0x41); code.push((u8)(0x50 + (reg & 7))); }
    void popReg(int reg)  { if (reg >= 8) code.push(0x41); code.push((u8)(0x58 + (reg & 7))); }

    void movRegImm64(int reg, i64 val) {
        code.push((u8)(0x48 | ((reg >= 8) ? 1 : 0)));
        code.push((u8)(0xB8 + (reg & 7)));
        for (int i = 0; i < 8; ++i) code.push((u8)((val >> (i * 8)) & 0xFF));
    }
    void movEaxImm32(u32 val) { code.push(0xB8); code.push32(val); }  // обнуляет верхние 32 бита rax

    void movRegReg(int dst, int src) { code.push(rexRB(src, dst)); code.push(0x89); code.push(modrmReg(3, src, dst)); }
    void addRegReg(int dst, int src) { code.push(rexRB(src, dst)); code.push(0x01); code.push(modrmReg(3, src, dst)); }
    void subRegReg(int dst, int src) { code.push(rexRB(src, dst)); code.push(0x29); code.push(modrmReg(3, src, dst)); }
    void imulRegReg(int dst, int src) { code.push(rexRB(dst, src)); code.push(0x0F); code.push(0xAF); code.push(modrmReg(3, dst, src)); }
    void cmpRegReg(int a, int b) { code.push(rexRB(b, a)); code.push(0x39); code.push(modrmReg(3, b, a)); }
    void testRegReg(int a, int b) { code.push(rexRB(b, a)); code.push(0x85); code.push(modrmReg(3, b, a)); }
    void negReg(int reg) { code.push((u8)(0x48 | ((reg >= 8) ? 1 : 0))); code.push(0xF7); code.push(modrmReg(3, 3, reg)); }
    void cqo() { code.push(0x48); code.push(0x99); }
    void idivReg(int reg) { code.push((u8)(0x48 | ((reg >= 8) ? 1 : 0))); code.push(0xF7); code.push(modrmReg(3, 7, reg)); }

    void setccAl(int cond) {
        static const u8 op[6] = { 0x94, 0x95, 0x9C, 0x9D, 0x9E, 0x9F };  // E,NE,L,GE,LE,G
        code.push(0x0F); code.push(op[cond]); code.push(modrmReg(3, 0, 0));
    }
    void movzxRaxAl() { code.push(0x48); code.push(0x0F); code.push(0xB6); code.push(modrmReg(3, RAX, RAX)); }

    void loadLocal(int reg, int offset) {
        code.push((u8)(0x48 | ((reg >= 8) ? 4 : 0)));
        code.push(0x8B);
        code.push((u8)(0x40 | ((reg & 7) << 3) | 0x05));
        code.push((u8)(i8)offset);
    }
    void storeLocal(int offset, int reg) {
        code.push((u8)(0x48 | ((reg >= 8) ? 4 : 0)));
        code.push(0x89);
        code.push((u8)(0x40 | ((reg & 7) << 3) | 0x05));
        code.push((u8)(i8)offset);
    }

    void leaRipStr(int reg, u32 strOffset) {
        code.push((u8)(0x48 | ((reg >= 8) ? 0x04 : 0)));
        code.push(0x8D); code.push((u8)(((reg & 7) << 3) | 0x05));
        fixups[nFixups++] = { code.len, strOffset };
        code.push32(0);   // заглушка disp32, патчится в finalize()
    }
    void int80() { code.push(0xCD); code.push(0x80); }
    void ret()   { code.push(0xC3); }
    void leaveOp() { code.push(0xC9); }
    void pushRbp() { pushReg(RBP); }
    void subRspImm32(u32 v) { code.push(0x48); code.push(0x81); code.push(0xEC); code.push32(v); }

    void callMainPlaceholder() {
        code.push(0xE8);
        callMainPatchOffset = code.len;
        code.push32(0);
    }

    // jmp/Jcc с забэкпатченным rel32; возвращает смещение патча (в code.d).
    u32 emitJmp() { code.push(0xE9); u32 p = code.len; code.push32(0); return p; }
    u32 emitJcc(int cond) {
        static const u8 op[6] = { 0x84, 0x85, 0x8C, 0x8D, 0x8E, 0x8F };  // JE,JNE,JL,JGE,JLE,JG
        code.push(0x0F); code.push(op[cond]); u32 p = code.len; code.push32(0); return p;
    }
    void patchJump(u32 patchOffset) {
        u32 rel = code.len - (patchOffset + 4);
        code.d[patchOffset + 0] = (u8)(rel & 0xFF);
        code.d[patchOffset + 1] = (u8)((rel >> 8) & 0xFF);
        code.d[patchOffset + 2] = (u8)((rel >> 16) & 0xFF);
        code.d[patchOffset + 3] = (u8)((rel >> 24) & 0xFF);
    }
    // Прыжок НАЗАД на уже известный offset (для while) - цель известна сразу,
    // патчить нечего, считаем rel32 на месте.
    void emitJmpTo(u32 target) {
        code.push(0xE9);
        u32 patchAt = code.len;
        code.push32(0);
        u32 rel = target - (patchAt + 4);
        code.d[patchAt + 0] = (u8)(rel & 0xFF);
        code.d[patchAt + 1] = (u8)((rel >> 8) & 0xFF);
        code.d[patchAt + 2] = (u8)((rel >> 16) & 0xFF);
        code.d[patchAt + 3] = (u8)((rel >> 24) & 0xFF);
    }

    u32 addString(const char* s, int n) {
        u32 off = rodata.len;
        for (int i = 0; i < n; ++i) rodata.push((u8)s[i]);
        rodata.push(0);
        return off;
    }

    // ==== выражения (рекурсивный спуск по приоритетам, результат всегда в RAX) ====
    void genExpr() { genLogicOr(); }

    void genPrimary() {
        if (cur.type == TK_NUM) { movRegImm64(RAX, cur.num); advance(); return; }
        if (cur.type == TK_IDENT) {
            Token nameTok = cur; advance();
            if (cur.type == TK_LPAREN) { genCallCommon(nameTok); return; }
            int idx = findLocal(nameTok);
            if (idx < 0) { error("неизвестная переменная"); return; }
            loadLocal(RAX, locals[idx].offset);
            return;
        }
        if (match(TK_LPAREN)) { genExpr(); if (!match(TK_RPAREN)) error("ожидался ')'"); return; }
        error("ожидалось выражение");
    }
    void genUnary() {
        if (match(TK_MINUS)) { genUnary(); negReg(RAX); return; }
        if (match(TK_NOT)) { genUnary(); testRegReg(RAX, RAX); setccAl(CC_E); movzxRaxAl(); return; }
        genPrimary();
    }
    void genMul() {
        genUnary();
        for (;;) {
            if (match(TK_STAR)) { pushReg(RAX); genUnary(); popReg(RCX); imulRegReg(RAX, RCX); }
            else if (match(TK_SLASH)) { pushReg(RAX); genUnary(); movRegReg(RBX, RAX); popReg(RAX); cqo(); idivReg(RBX); }
            else if (match(TK_PERCENT)) { pushReg(RAX); genUnary(); movRegReg(RBX, RAX); popReg(RAX); cqo(); idivReg(RBX); movRegReg(RAX, RDX); }
            else break;
        }
    }
    void genAdd() {
        genMul();
        for (;;) {
            if (match(TK_PLUS)) { pushReg(RAX); genMul(); popReg(RCX); addRegReg(RAX, RCX); }
            else if (match(TK_MINUS)) { pushReg(RAX); genMul(); movRegReg(RCX, RAX); popReg(RAX); subRegReg(RAX, RCX); }
            else break;
        }
    }
    void genRel() {
        genAdd();
        for (;;) {
            int cc;
            if (cur.type == TK_LT) cc = CC_L; else if (cur.type == TK_GT) cc = CC_G;
            else if (cur.type == TK_LE) cc = CC_LE; else if (cur.type == TK_GE) cc = CC_GE;
            else break;
            advance();
            pushReg(RAX); genAdd(); popReg(RCX);
            cmpRegReg(RCX, RAX); setccAl(cc); movzxRaxAl();
        }
    }
    void genEq() {
        genRel();
        for (;;) {
            int cc;
            if (cur.type == TK_EQ) cc = CC_E; else if (cur.type == TK_NE) cc = CC_NE;
            else break;
            advance();
            pushReg(RAX); genRel(); popReg(RCX);
            cmpRegReg(RCX, RAX); setccAl(cc); movzxRaxAl();
        }
    }
    void genLogicAnd() {
        genEq();
        while (cur.type == TK_AND) {
            advance();
            testRegReg(RAX, RAX);
            u32 pShort = emitJcc(CC_E);       // lhs==0 -> результат 0, пропустить rhs
            genEq();
            testRegReg(RAX, RAX); setccAl(CC_NE); movzxRaxAl();   // нормализовать в 0/1
            u32 pEnd = emitJmp();
            patchJump(pShort);
            movRegImm64(RAX, 0);
            patchJump(pEnd);
        }
    }
    void genLogicOr() {
        genLogicAnd();
        while (cur.type == TK_OR) {
            advance();
            testRegReg(RAX, RAX);
            u32 pShort = emitJcc(CC_NE);      // lhs!=0 -> результат 1, пропустить rhs
            genLogicAnd();
            testRegReg(RAX, RAX); setccAl(CC_NE); movzxRaxAl();
            u32 pEnd = emitJmp();
            patchJump(pShort);
            movRegImm64(RAX, 1);
            patchJump(pEnd);
        }
    }

    // ==== аргументы вызова: каждый вычисляется и кладётся на стек по порядку;
    // строки - это lea адреса (тоже на стек), только литералы (нет строкового
    // типа переменных в v0.1). После сбора - вызывающий сам делает pop в нужные
    // регистры В ОБРАТНОМ порядке (последний push - первый pop). ====
    struct ArgInfo { bool isStr; u32 strLen; };
    bool parseCallArgs(ArgInfo* kinds, int& n, int maxArgs) {
        n = 0;
        if (cur.type == TK_RPAREN) return true;
        for (;;) {
            if (n >= maxArgs) { error("слишком много аргументов"); return false; }
            if (cur.type == TK_STR) {
                u32 off = addString(cur.strbuf, cur.strlen);
                u32 slen = (u32)cur.strlen;
                advance();
                leaRipStr(RAX, off);
                pushReg(RAX);
                kinds[n] = { true, slen };
            } else {
                genExpr();
                pushReg(RAX);
                kinds[n] = { false, 0 };
            }
            ++n;
            if (!match(TK_COMMA)) break;
        }
        return true;
    }

    // ==== один оператор ====
    void parseDecl() {
        advance();   // 'int'
        if (cur.type != TK_IDENT) { error("ожидалось имя переменной"); return; }
        Token nameTok = cur; advance();
        if (findLocal(nameTok) >= 0) { error("переменная уже объявлена"); return; }
        if (nLocals >= kMaxLocals) { error("слишком много локальных переменных (максимум 16 в v0.1)"); return; }
        if (!match(TK_ASSIGN)) { error("v0.1: переменная объявляется только с инициализацией (int x = ...;)"); return; }
        genExpr();
        if (!match(TK_SEMI)) { error("ожидался ';'"); return; }
        int offset = -8 * (nLocals + 1);
        locals[nLocals].name = nameTok.start; locals[nLocals].len = nameTok.len; locals[nLocals].offset = offset;
        ++nLocals;
        storeLocal(offset, RAX);
    }

    void parseAssign(const Token& nameTok) {
        int idx = findLocal(nameTok);
        if (idx < 0) { error("неизвестная переменная"); return; }
        genExpr();
        if (!match(TK_SEMI)) { error("ожидался ';'"); return; }
        storeLocal(locals[idx].offset, RAX);
    }

    // Разбор+кодоген вызова (интринсик syscall'а ИЛИ пользовательская функция) -
    // общий код для вызова-оператора и вызова-выражения. Предполагает, что
    // cur == TK_LPAREN (ещё не съеден). Результат (если есть) оказывается в RAX.
    void genCallCommon(const Token& nameTok) {
        if (!match(TK_LPAREN)) { error("ожидался '('"); return; }
        ArgInfo k[8]; int n = 0;
        if (!parseCallArgs(k, n, 8)) return;
        if (!match(TK_RPAREN)) { error("ожидался ')'"); return; }
        if (hadError) return;

        auto wantN = [&](int want) -> bool { if (n != want) { error("неверное число аргументов"); return false; } return true; };
        auto wantNum = [&](int i) -> bool { if (k[i].isStr) { error("ожидалось число, получена строка"); return false; } return true; };

        if (identEq(nameTok, "exit")) {
            if (!wantN(0)) return;
            movEaxImm32(0); int80();
        } else if (identEq(nameTok, "print")) {
            if (!wantN(1)) return;
            if (!k[0].isStr) { error("print(строка) ожидает строковый литерал"); return; }
            popReg(RDI);
            movRegImm64(RSI, (i64)k[0].strLen);
            movEaxImm32(1); int80();
        } else if (identEq(nameTok, "getpid")) {
            if (!wantN(0)) return;
            movEaxImm32(2); int80();
        } else if (identEq(nameTok, "clear")) {
            if (!wantN(1) || !wantNum(0)) return;
            popReg(RDI);
            movEaxImm32(11); int80();
        } else if (identEq(nameTok, "rect")) {
            if (!wantN(5)) return;
            for (int i = 0; i < 5; ++i) if (!wantNum(i)) return;
            popReg(R8); popReg(R10); popReg(RDX); popReg(RSI); popReg(RDI);
            movEaxImm32(12); int80();
        } else if (identEq(nameTok, "text")) {
            if (!wantN(4)) return;
            if (k[0].isStr || k[1].isStr || !k[2].isStr || k[3].isStr) { error("text(x,y,строка,цвет)"); return; }
            popReg(R10); popReg(RDX); popReg(RSI); popReg(RDI);
            movEaxImm32(13); int80();
        } else if (identEq(nameTok, "pixel")) {
            if (!wantN(3)) return;
            for (int i = 0; i < 3; ++i) if (!wantNum(i)) return;
            popReg(RDX); popReg(RSI); popReg(RDI);
            movEaxImm32(14); int80();
        } else if (identEq(nameTok, "flush")) {
            if (!wantN(0)) return;
            movEaxImm32(15); int80();
        } else if (identEq(nameTok, "wait")) {
            if (!wantN(0)) return;
            movEaxImm32(21); int80();
        } else {
            int fi = findFuncSig(nameTok);
            if (fi < 0) { error("неизвестная функция (не syscall-интринсик и не объявлена в этом файле)"); return; }
            if (n != funcs[fi].paramCount) { error("неверное число аргументов при вызове функции"); return; }
            static const int argRegs[4] = { RDI, RSI, RDX, RCX };
            for (int i = n - 1; i >= 0; --i) popReg(argRegs[i]);
            code.push(0xE8);
            callFixups[nCallFixups] = { code.len, fi };
            ++nCallFixups;
            code.push32(0);
        }
    }

    // Вызов-оператор (со своей ';') - тонкая обёртка над общим genCallCommon,
    // которая также используется для вызова-выражения в genPrimary().
    void parseCallStatement(const Token& nameTok) {
        genCallCommon(nameTok);
        if (!match(TK_SEMI)) { error("ожидался ';' после вызова"); return; }
    }

    // Блок { ... } - используется телом if/else/while. Локальные переменные
    // НЕ блочно-скоупятся в v0.1 (упрощение): объявленные внутри остаются
    // видны и после блока, offset'ы в общем плоском фрейме main().
    void parseBlockStmts() {
        if (!match(TK_LBRACE)) { error("ожидался '{'"); return; }
        while (cur.type != TK_RBRACE && cur.type != TK_EOF && !hadError) parseStatement();
        if (!match(TK_RBRACE)) { if (!hadError) error("ожидался '}'"); }
    }

    void parseIf() {
        advance();   // 'if'
        if (!match(TK_LPAREN)) { error("ожидался '(' после if"); return; }
        genExpr();
        if (!match(TK_RPAREN)) { error("ожидался ')'"); return; }
        testRegReg(RAX, RAX);
        u32 pElse = emitJcc(CC_E);       // условие ложно -> на else/конец
        parseBlockStmts();
        if (cur.type == TK_IDENT && identEq(cur, "else")) {
            advance();
            u32 pEnd = emitJmp();        // конец then-ветки -> пропустить else
            patchJump(pElse);
            parseBlockStmts();
            patchJump(pEnd);
        } else {
            patchJump(pElse);
        }
    }

    void parseWhile() {
        advance();   // 'while'
        u32 loopStart = code.len;
        if (!match(TK_LPAREN)) { error("ожидался '(' после while"); return; }
        genExpr();
        if (!match(TK_RPAREN)) { error("ожидался ')'"); return; }
        testRegReg(RAX, RAX);
        u32 pEnd = emitJcc(CC_E);        // условие ложно -> выход из цикла
        parseBlockStmts();
        emitJmpTo(loopStart);
        patchJump(pEnd);
    }

    void parseReturn() {
        advance();   // 'return'
        if (cur.type != TK_SEMI) genExpr();   // необязательное значение (в rax)
        if (!match(TK_SEMI)) { error("ожидался ';'"); return; }
        leaveOp(); ret();   // досрочный выход - тот же эпилог, что и в конце main()
    }

    void parseStatement() {
        if (cur.type == TK_IDENT && identEq(cur, "int"))    { parseDecl(); return; }
        if (cur.type == TK_IDENT && identEq(cur, "if"))     { parseIf(); return; }
        if (cur.type == TK_IDENT && identEq(cur, "while"))  { parseWhile(); return; }
        if (cur.type == TK_IDENT && identEq(cur, "return")) { parseReturn(); return; }
        if (cur.type != TK_IDENT) { error("ожидался оператор"); return; }
        Token nameTok = cur; advance();
        if (cur.type == TK_LPAREN) { parseCallStatement(nameTok); return; }
        if (cur.type == TK_ASSIGN) { advance(); parseAssign(nameTok); return; }
        error("ожидался вызов функции или присваивание");
    }

    // ---- func ИМЯ(параметры) { ... } - одна функция. Сигнатура (имя/число
    // параметров) уже известна из collectSignatures(), здесь только кодоген:
    // пролог, укладка регистров-аргументов в слоты фрейма, тело, эпилог. ----
    bool parseFunc() {
        advance();   // 'func'
        if (cur.type != TK_IDENT) { error("ожидалось имя функции"); return false; }
        Token nameTok = cur; advance();
        int fi = findFuncSig(nameTok);
        if (fi < 0) { error("внутренняя ошибка: функция не найдена в сигнатурах"); return false; }

        if (!match(TK_LPAREN)) { error("ожидался '('"); return false; }
        nLocals = 0;
        if (cur.type != TK_RPAREN) {
            for (;;) {
                if (!(cur.type == TK_IDENT && identEq(cur, "int"))) { error("ожидался тип параметра 'int'"); return false; }
                advance();
                if (cur.type != TK_IDENT) { error("ожидалось имя параметра"); return false; }
                Token pname = cur; advance();
                if (nLocals >= kMaxLocals) { error("слишком много параметров"); return false; }
                int offset = -8 * (nLocals + 1);
                locals[nLocals] = { pname.start, pname.len, offset };
                ++nLocals;
                if (!match(TK_COMMA)) break;
            }
        }
        if (!match(TK_RPAREN)) { error("ожидался ')'"); return false; }
        if (!match(TK_LBRACE)) { error("ожидался '{'"); return false; }

        funcs[fi].codeOffset = code.len;
        funcs[fi].defined = true;
        pushRbp();
        movRegReg(RBP, RSP);
        subRspImm32(kFrameSize);
        static const int argRegs[4] = { RDI, RSI, RDX, RCX };
        int pc = funcs[fi].paramCount;
        for (int i = 0; i < pc; ++i) storeLocal(locals[i].offset, argRegs[i]);

        while (cur.type != TK_RBRACE && cur.type != TK_EOF && !hadError) parseStatement();
        if (!match(TK_RBRACE)) { if (!hadError) error("ожидался '}'"); return false; }
        leaveOp(); ret();
        return !hadError;
    }

    // ---- программа: последовательность func-объявлений ----
    bool parseProgram() {
        while (cur.type != TK_EOF && !hadError) {
            if (!(cur.type == TK_IDENT && identEq(cur, "func"))) { error("ожидалось 'func'"); return false; }
            if (!parseFunc()) return false;
        }
        return !hadError;
    }
};

bool compileImpl(const char* src, Out errOut, u8** outBuf, u64* outSize) {
    Compiler c;
    c.errOut = errOut;

    // Предпроход: сигнатуры всех func (имя+число параметров), чтобы вызовы
    // "вперёд" по файлу работали ещё до генерации кода.
    if (!c.collectSignatures(src)) return false;
    c.initLex(src);

    // _start: call main (патчится ниже) ; безопасный фолбэк exit(0), если main вернулась
    c.callMainPlaceholder();
    c.movEaxImm32(0); c.int80();

    bool ok = c.parseProgram();

    if (!ok) { c.code.free(); c.rodata.free(); return false; }

    int mainIdx = -1;
    for (int i = 0; i < c.nFuncs; ++i) if (Compiler::funcNameEq(c.funcs[i], "main")) { mainIdx = i; break; }
    // патч call main (rel32 относительно конца call-инструкции)
    {
        u32 rel = c.funcs[mainIdx].codeOffset - (c.callMainPatchOffset + 4);
        c.code.d[c.callMainPatchOffset + 0] = (u8)(rel & 0xFF);
        c.code.d[c.callMainPatchOffset + 1] = (u8)((rel >> 8) & 0xFF);
        c.code.d[c.callMainPatchOffset + 2] = (u8)((rel >> 16) & 0xFF);
        c.code.d[c.callMainPatchOffset + 3] = (u8)((rel >> 24) & 0xFF);
    }
    // патч всех call rel32 на пользовательские функции
    for (int i = 0; i < c.nCallFixups; ++i) {
        u32 target = c.funcs[c.callFixups[i].funcIndex].codeOffset;
        u32 patchAt = c.callFixups[i].patchOffset;
        u32 rel = target - (patchAt + 4);
        c.code.d[patchAt + 0] = (u8)(rel & 0xFF);
        c.code.d[patchAt + 1] = (u8)((rel >> 8) & 0xFF);
        c.code.d[patchAt + 2] = (u8)((rel >> 16) & 0xFF);
        c.code.d[patchAt + 3] = (u8)((rel >> 24) & 0xFF);
    }
    // патч всех lea rip-relative на строки (rodata идёт сразу за кодом)
    u32 codeLen = c.code.len;
    for (int i = 0; i < c.nFixups; ++i) {
        u32 target = codeLen + c.fixups[i].strOffset;
        u32 patchAt = c.fixups[i].patchOffset;
        u32 rel = target - (patchAt + 4);
        c.code.d[patchAt + 0] = (u8)(rel & 0xFF);
        c.code.d[patchAt + 1] = (u8)((rel >> 8) & 0xFF);
        c.code.d[patchAt + 2] = (u8)((rel >> 16) & 0xFF);
        c.code.d[patchAt + 3] = (u8)((rel >> 24) & 0xFF);
    }

    u64 total = (u64)codeLen + c.rodata.len;
    u8* buf = static_cast<u8*>(heap::kmalloc(total ? total : 1));
    if (codeLen) memcpy(buf, c.code.d, codeLen);
    if (c.rodata.len) memcpy(buf + codeLen, c.rodata.d, c.rodata.len);
    c.code.free(); c.rodata.free();

    if (outBuf) { *outBuf = buf; if (outSize) *outSize = total; }
    else heap::kfree(buf);
    return true;
}

} // namespace

bool check(const char* src, Out out) { return compileImpl(src, out, nullptr, nullptr); }
bool compile(const char* src, u8** outBuf, u64* outSize, Out errOut) { return compileImpl(src, errOut, outBuf, outSize); }

} // namespace yvak::cc
