// YvakOS - YScript implementation (see script.hpp).
// Single-pass compiler: source -> bytecode -> stack VM. Python-like, indentation
// based, English keywords. Integers are exact i64; floats are fixed-point 16.16.
#include "script.hpp"
#include "host.hpp"
#include "../types.h"
#include "../mem/heap.hpp"

namespace yvak::lang {

using namespace yvak;

namespace {

// ------------------------------------------------------------------ limits
constexpr int  MAX_FUNCS   = 128;
constexpr int  MAX_LOCALS  = 128;
constexpr int  MAX_CONSTS  = 1024;
constexpr int  MAX_OBJS    = 8192;     // tracked strings/lists freed after a run
constexpr int  STACK_MAX   = 2048;
constexpr int  FRAMES_MAX  = 128;
constexpr int  LOOP_MAX    = 32;
constexpr int  PATCH_MAX   = 256;
constexpr int  RANGE_CAP   = 1000000;  // guard against huge range()

constexpr int  FP = 16;                // fixed-point fraction bits for floats
constexpr i64  FP_ONE = (i64)1 << FP;

Out g_out = nullptr;
void emit_(const char* s) { if (g_out) g_out(s); }

// ------------------------------------------------------------------ utils
int  slen(const char* s) { int n = 0; while (s[n]) ++n; return n; }
bool nameEq(const char* a, int al, const char* b, int bl) {
    if (al != bl) return false;
    for (int i = 0; i < al; ++i) if (a[i] != b[i]) return false;
    return true;
}
i64 ipow10(int k) { i64 r = 1; while (k-- > 0) r *= 10; return r; }

int i64ToStr(i64 v, char* out) {
    int n = 0; bool neg = v < 0;
    unsigned long long u = neg ? (unsigned long long)(-(v + 1)) + 1ULL : (unsigned long long)v;
    char tmp[24]; int t = 0;
    if (u == 0) tmp[t++] = '0';
    while (u) { tmp[t++] = (char)('0' + u % 10); u /= 10; }
    if (neg) out[n++] = '-';
    while (t) out[n++] = tmp[--t];
    out[n] = 0; return n;
}
void fpToStr(i64 v, char* out) {                 // fixed-point 16.16 -> text
    int n = 0; bool neg = v < 0; if (neg) v = -v;
    i64 ip = v >> FP; u64 frac = (u64)(v & (FP_ONE - 1));
    if (neg && (ip || frac)) out[n++] = '-';
    n += i64ToStr(ip, out + n);
    if (frac) {
        char fd[6]; int fn = 0;
        for (int i = 0; i < 5; ++i) { frac *= 10; fd[fn++] = (char)('0' + (frac >> FP)); frac &= (FP_ONE - 1); }
        while (fn > 0 && fd[fn - 1] == '0') --fn;
        if (fn) { out[n++] = '.'; for (int i = 0; i < fn; ++i) out[n++] = fd[i]; }
        else { out[n++] = '.'; out[n++] = '0'; }
    } else { out[n++] = '.'; out[n++] = '0'; }
    out[n] = 0;
}

// ------------------------------------------------------------------ values
enum VT : u8 { V_NONE, V_INT, V_FLT, V_BOOL, V_STR, V_LIST, V_STRUCT };
struct List;
struct Value { u8 t; i64 i; const char* s; List* l; };
struct List { Value* items; int len; int cap; int typeId; };   // typeId>=0 for struct instances

Value vNone()        { return { V_NONE, 0, nullptr, nullptr }; }
Value vInt(i64 x)    { return { V_INT,  x, nullptr, nullptr }; }
Value vFlt(i64 x)    { return { V_FLT,  x, nullptr, nullptr }; }
Value vBool(bool b)  { return { V_BOOL, b ? 1 : 0, nullptr, nullptr }; }
Value vStr(const char* s) { return { V_STR, 0, s, nullptr }; }
Value vList(List* p) { return { V_LIST, 0, nullptr, p }; }
Value vStruct(List* p) { return { V_STRUCT, 0, nullptr, p }; }

i64 toFP(const Value& v) { return v.t == V_FLT ? v.i : (v.i << FP); }   // int/bool -> fixed
bool isNum(const Value& v) { return v.t == V_INT || v.t == V_FLT || v.t == V_BOOL; }

// ------------------------------------------------------------------ object tracking
void*  g_objs[MAX_OBJS]; int g_nobjs = 0;
void track(void* p) { if (p && g_nobjs < MAX_OBJS) g_objs[g_nobjs++] = p; }

char* dupStr(const char* s, int len) {
    char* p = static_cast<char*>(heap::kmalloc(len + 1));
    if (!p) return nullptr;
    for (int i = 0; i < len; ++i) p[i] = s[i];
    p[len] = 0; track(p); return p;
}
// Copy a string literal, decoding escapes: \n \t \r \\ \" \' \0.
char* dupStrEsc(const char* s, int len) {
    char* p = static_cast<char*>(heap::kmalloc(len + 1));
    if (!p) return nullptr;
    int o = 0;
    for (int i = 0; i < len; ++i) {
        if (s[i] == '\\' && i + 1 < len) {
            char c = s[++i];
            p[o++] = c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == '0' ? '\0' : c;
        } else p[o++] = s[i];
    }
    p[o] = 0; track(p); return p;
}
List* newList(int cap) {
    if (cap < 4) cap = 4;
    List* L = static_cast<List*>(heap::kmalloc(sizeof(List)));
    if (!L) return nullptr;
    L->items = static_cast<Value*>(heap::kmalloc(sizeof(Value) * cap));
    L->len = 0; L->cap = cap; L->typeId = -1;
    track(L); track(L->items);
    return L;
}
void listPush(List* L, Value v) {
    if (!L) return;
    if (L->len >= L->cap) {
        int nc = L->cap * 2;
        Value* ni = static_cast<Value*>(heap::kmalloc(sizeof(Value) * nc));
        if (!ni) return;
        for (int i = 0; i < L->len; ++i) ni[i] = L->items[i];
        heap::kfree(L->items); L->items = ni; L->cap = nc; track(ni);
    }
    L->items[L->len++] = v;
}

// ------------------------------------------------------------------ tokens
enum Tk : u8 {
    T_EOF, T_NEWLINE, T_INDENT, T_DEDENT,
    T_NUMINT, T_NUMFLT, T_STR, T_NAME,
    T_DEF, T_IF, T_ELIF, T_ELSE, T_WHILE, T_FOR, T_IN, T_RETURN,
    T_BREAK, T_CONTINUE, T_PASS, T_AND, T_OR, T_NOT, T_TRUE, T_FALSE, T_NONE_, T_STRUCT,
    T_LP, T_RP, T_LB, T_RB, T_COMMA, T_COLON, T_ASSIGN, T_DOT,
    T_PLUS, T_MINUS, T_STAR, T_SLASH, T_PERCENT,
    T_AMP, T_PIPE, T_CARET, T_TILDE, T_SHL, T_SHR,
    T_EQ, T_NE, T_LT, T_GT, T_LE, T_GE, T_ERR,
};
struct Token { u8 type; const char* start; int len; int line; i64 num; };

Token* g_toks = nullptr; int g_ntoks = 0; int g_cur = 0;
bool g_hadError = false;

void errorAt(int line, const char* msg) {
    if (g_hadError) return;
    g_hadError = true;
    char b[16]; i64ToStr(line, b);
    emit_("line "); emit_(b); emit_(": error: "); emit_(msg); emit_("\n");
    g_cur = g_ntoks - 1;
}

// ------------------------------------------------------------------ lexer
bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isHex(char c) { return isDigit(c) || (c>='a'&&c<='f') || (c>='A'&&c<='F'); }
bool isAlpha(char c) { return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||c=='_'||(u8)c>=0x80; }
bool isAlnum(char c) { return isAlpha(c) || isDigit(c); }

u8 keyword(const char* s, int len) {
    struct KW { const char* w; u8 t; };
    static const KW kws[] = {
        {"def",T_DEF},{"if",T_IF},{"elif",T_ELIF},{"else",T_ELSE},{"while",T_WHILE},
        {"for",T_FOR},{"in",T_IN},{"return",T_RETURN},{"break",T_BREAK},
        {"continue",T_CONTINUE},{"pass",T_PASS},{"and",T_AND},{"or",T_OR},
        {"not",T_NOT},{"True",T_TRUE},{"False",T_FALSE},{"None",T_NONE_},{"struct",T_STRUCT},
    };
    for (const KW& k : kws) if (nameEq(s, len, k.w, slen(k.w))) return k.t;
    return T_NAME;
}

// Growable token push.
int g_tcap = 0;
void pushTok(u8 type, const char* start, int len, int line, i64 num) {
    if (g_ntoks >= g_tcap) {
        int nc = g_tcap ? g_tcap * 2 : 256;
        Token* nt = static_cast<Token*>(heap::kmalloc(nc * sizeof(Token)));
        if (!nt) return;
        for (int i = 0; i < g_ntoks; ++i) nt[i] = g_toks[i];
        if (g_toks) heap::kfree(g_toks);
        g_toks = nt; g_tcap = nc;
    }
    g_toks[g_ntoks++] = { type, start, len, line, num };
}

bool lex(const char* src) {
    g_toks = nullptr; g_ntoks = 0; g_tcap = 0;
    int line = 1;
    int indentStack[64]; int isp = 0; indentStack[isp++] = 0;
    int bracket = 0;                         // depth of () [] - suppresses newlines
    const char* p = src;
    bool atLineStart = true;

    while (*p) {
        if (atLineStart && bracket == 0) {
            // Measure indentation; skip blank / comment-only lines.
            const char* q = p; int indent = 0;
            while (*q == ' ' || *q == '\t') { indent += (*q == '\t') ? 4 : 1; ++q; }
            if (*q == '\n') { ++line; p = q + 1; continue; }         // blank line
            if (*q == '#') { while (*q && *q != '\n') ++q; if (*q == '\n') { ++line; ++q; } p = q; continue; }  // comment-only line
            if (*q == 0) { p = q; break; }
            p = q;
            if (indent > indentStack[isp - 1]) {
                if (isp < 64) indentStack[isp++] = indent;
                pushTok(T_INDENT, p, 0, line, 0);
            } else while (indent < indentStack[isp - 1]) {
                --isp; pushTok(T_DEDENT, p, 0, line, 0);
            }
            atLineStart = false;
        }

        char c = *p;
        if (c == '\n') {
            ++line;
            if (bracket == 0) { pushTok(T_NEWLINE, p, 0, line, 0); atLineStart = true; }
            ++p; continue;
        }
        if (c == ' ' || c == '\t' || c == '\r') { ++p; continue; }
        if (c == '#') { while (*p && *p != '\n') ++p; continue; }

        const char* s = p;
        if (isDigit(c)) {
            if (c == '0' && (p[1] == 'x' || p[1] == 'X')) {   // hex int
                p += 2; i64 v = 0; while (isHex(*p)) { char d = *p; int nv = isDigit(d)?d-'0':(d|32)-'a'+10; v = v*16+nv; ++p; }
                pushTok(T_NUMINT, s, (int)(p - s), line, v); continue;
            }
            i64 ip = 0; while (isDigit(*p)) { ip = ip * 10 + (*p - '0'); ++p; }
            if (*p == '.' && isDigit(p[1])) {
                ++p; i64 fnum = 0; int k = 0;
                while (isDigit(*p) && k < 6) { fnum = fnum*10 + (*p-'0'); ++p; ++k; }
                while (isDigit(*p)) ++p;
                i64 val = (ip << FP) + ((fnum << FP) / ipow10(k));
                pushTok(T_NUMFLT, s, (int)(p - s), line, val);
            } else pushTok(T_NUMINT, s, (int)(p - s), line, ip);
            continue;
        }
        if (isAlpha(c)) {
            while (isAlnum(*p)) ++p;
            int len = (int)(p - s);
            pushTok(keyword(s, len), s, len, line, 0);
            continue;
        }
        if (c == '"' || c == '\'') {
            char quote = c; ++p; const char* cs = p;
            while (*p && *p != quote) { if (*p == '\n') ++line; ++p; }
            int len = (int)(p - cs);
            if (*p == quote) ++p;
            pushTok(T_STR, cs, len, line, 0);
            continue;
        }
        ++p;
        switch (c) {
            case '(': ++bracket; pushTok(T_LP, s, 1, line, 0); break;
            case ')': if (bracket) --bracket; pushTok(T_RP, s, 1, line, 0); break;
            case '[': ++bracket; pushTok(T_LB, s, 1, line, 0); break;
            case ']': if (bracket) --bracket; pushTok(T_RB, s, 1, line, 0); break;
            case ',': pushTok(T_COMMA, s, 1, line, 0); break;
            case ':': pushTok(T_COLON, s, 1, line, 0); break;
            case '.': pushTok(T_DOT, s, 1, line, 0); break;
            case '+': pushTok(T_PLUS, s, 1, line, 0); break;
            case '-': pushTok(T_MINUS, s, 1, line, 0); break;
            case '*': pushTok(T_STAR, s, 1, line, 0); break;
            case '/': pushTok(T_SLASH, s, 1, line, 0); break;
            case '%': pushTok(T_PERCENT, s, 1, line, 0); break;
            case '&': pushTok(T_AMP, s, 1, line, 0); break;
            case '|': pushTok(T_PIPE, s, 1, line, 0); break;
            case '^': pushTok(T_CARET, s, 1, line, 0); break;
            case '~': pushTok(T_TILDE, s, 1, line, 0); break;
            case '<': if (*p=='=') { ++p; pushTok(T_LE,s,2,line,0); } else if (*p=='<') { ++p; pushTok(T_SHL,s,2,line,0); } else pushTok(T_LT,s,1,line,0); break;
            case '>': if (*p=='=') { ++p; pushTok(T_GE,s,2,line,0); } else if (*p=='>') { ++p; pushTok(T_SHR,s,2,line,0); } else pushTok(T_GT,s,1,line,0); break;
            case '=': if (*p=='=') { ++p; pushTok(T_EQ,s,2,line,0); } else pushTok(T_ASSIGN,s,1,line,0); break;
            case '!': if (*p=='=') { ++p; pushTok(T_NE,s,2,line,0); } else pushTok(T_ERR,s,1,line,0); break;
            default: pushTok(T_ERR, s, 1, line, 0); break;
        }
    }
    if (bracket == 0 && g_ntoks > 0 && g_toks[g_ntoks-1].type != T_NEWLINE) pushTok(T_NEWLINE, p, 0, line, 0);
    while (isp > 1) { --isp; pushTok(T_DEDENT, p, 0, line, 0); }
    pushTok(T_EOF, p, 0, line, 0);
    return true;
}

// ------------------------------------------------------------------ bytecode
enum Op : u8 {
    OP_CONST, OP_NONE, OP_TRUE, OP_FALSE,
    OP_GET, OP_STORE,
    OP_LIST, OP_INDEX_GET, OP_INDEX_SET, OP_LEN,
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_NEG,
    OP_BAND, OP_BOR, OP_BXOR, OP_BNOT, OP_SHL, OP_SHR,
    OP_EQ, OP_NE, OP_LT, OP_GT, OP_LE, OP_GE, OP_NOT,
    OP_JMP, OP_JMP_FALSE, OP_JMP_F_KEEP, OP_JMP_T_KEEP, OP_LOOP,
    OP_CALL, OP_BUILTIN, OP_RET, OP_POP,
    OP_NEW_STRUCT, OP_GET_FIELD, OP_SET_FIELD,
};

struct Buf { u8* d; u32 len; u32 cap; };
void bufByte(Buf& b, u8 v) {
    if (b.len >= b.cap) {
        u32 nc = b.cap ? b.cap * 2 : 64;
        u8* nd = static_cast<u8*>(heap::kmalloc(nc));
        if (!nd) return;
        for (u32 i = 0; i < b.len; ++i) nd[i] = b.d[i];
        if (b.d) heap::kfree(b.d);
        b.d = nd; b.cap = nc;
    }
    b.d[b.len++] = v;
}

struct Fn { const char* name; int nameLen; u8 arity; int nLocals; int startTok; Buf code; };
Fn    g_fns[MAX_FUNCS]; int g_nfns = 0;
Value g_consts[MAX_CONSTS]; int g_nconsts = 0;

// struct types
constexpr int MAX_STRUCTS = 64;
struct StructType { const char* name; int nameLen; const char* fname[32]; int flen[32]; int nfields; };
StructType g_structs[MAX_STRUCTS]; int g_nstructs = 0;

struct Local { const char* name; int len; };
Local g_locals[MAX_LOCALS]; int g_nlocals = 0;
Fn*   g_cf = nullptr;                 // function being compiled (nullptr => main)
Buf   g_main = { nullptr, 0, 0 };     // implicit top-level program
int   g_mainLocals = 0;
Buf*  g_code = nullptr;

// loop context for break/continue
struct Loop { int contTok; int breakPatch[PATCH_MAX]; int nbreak; int contPatch[PATCH_MAX]; int ncont; };
Loop g_loops[LOOP_MAX]; int g_nloops = 0;

void resetAll() {
    g_toks = nullptr; g_ntoks = 0; g_cur = 0; g_tcap = 0;
    g_nfns = 0; g_nconsts = 0; g_nobjs = 0; g_nlocals = 0; g_nstructs = 0;
    g_cf = nullptr; g_hadError = false;
    g_main = Buf{ nullptr, 0, 0 }; g_code = nullptr; g_nloops = 0;
}
void freeAll() {
    if (g_toks) { heap::kfree(g_toks); g_toks = nullptr; }
    for (int i = 0; i < g_nfns; ++i) if (g_fns[i].code.d) heap::kfree(g_fns[i].code.d);
    if (g_main.d) heap::kfree(g_main.d);
    for (int i = 0; i < g_nobjs; ++i) if (g_objs[i]) heap::kfree(g_objs[i]);
}

// ------------------------------------------------------------------ emitters
void emitByte(u8 b) { if (g_code) bufByte(*g_code, b); }
void emitOp(Op o) { emitByte((u8)o); }
void emitU16(int v) { emitByte((u8)(v & 0xFF)); emitByte((u8)((v >> 8) & 0xFF)); }
int  emitJump(Op o) { emitOp(o); emitByte(0xFF); emitByte(0xFF); return (int)g_code->len - 2; }
void patchJump(int at) {
    int off = (int)g_code->len - (at + 2);
    g_code->d[at] = (u8)(off & 0xFF); g_code->d[at + 1] = (u8)((off >> 8) & 0xFF);
}
void patchJumpTo(int at, int target) {
    int off = target - (at + 2);
    g_code->d[at] = (u8)(off & 0xFF); g_code->d[at + 1] = (u8)((off >> 8) & 0xFF);
}
void emitLoopTo(int target) {
    emitOp(OP_LOOP);
    int off = (int)g_code->len + 2 - target;
    emitByte((u8)(off & 0xFF)); emitByte((u8)((off >> 8) & 0xFF));
}
int addConst(Value v) { if (g_nconsts >= MAX_CONSTS) { errorAt(0, "too many constants"); return 0; } g_consts[g_nconsts] = v; return g_nconsts++; }
void emitConst(Value v) { emitOp(OP_CONST); emitU16(addConst(v)); }

int  resolveLocal(const char* n, int len) { for (int i = g_nlocals - 1; i >= 0; --i) if (nameEq(g_locals[i].name, g_locals[i].len, n, len)) return i; return -1; }
int  addLocal(const char* n, int len) { if (g_nlocals >= MAX_LOCALS) { errorAt(0, "too many variables"); return 0; } g_locals[g_nlocals] = { n, len }; return g_nlocals++; }
int  ensureLocal(const char* n, int len) { int s = resolveLocal(n, len); return s >= 0 ? s : addLocal(n, len); }
int  resolveFn(const char* n, int len) { for (int i = 0; i < g_nfns; ++i) if (nameEq(g_fns[i].name, g_fns[i].nameLen, n, len)) return i; return -1; }
int  resolveStruct(const char* n, int len) { for (int i = 0; i < g_nstructs; ++i) if (nameEq(g_structs[i].name, g_structs[i].nameLen, n, len)) return i; return -1; }
int  fieldIndex(int typeId, const char* n, int len) { StructType& s = g_structs[typeId]; for (int i = 0; i < s.nfields; ++i) if (nameEq(s.fname[i], s.flen[i], n, len)) return i; return -1; }
int  fieldConst(Token f) { return addConst(vStr(dupStr(f.start, f.len))); }

// builtins
int builtinId(const char* n, int len) {
    static const char* names[] = {
        "print","len","str","int","float","range","append","abs","input","bool","chr","ord",     // 0..11
        "alloc","free","peek8","peek16","peek32","poke8","poke16","poke32",                        // 12..19
        "open","read","write","close","read_file","write_file",                                    // 20..25
        "ticks","uptime","sleep",                                                                  // 26..28
        "window","gfx_clear","gfx_rect","gfx_pixel","gfx_line","gfx_text","gfx_flush","poll_event",// 29..36
        "syscall","hex","rgb",                                                                     // 37..39
    };
    for (int i = 0; i < (int)(sizeof(names)/sizeof(names[0])); ++i) if (nameEq(n, len, names[i], slen(names[i]))) return i;
    return -1;
}

// ------------------------------------------------------------------ parser helpers
Token& peek() { return g_toks[g_cur]; }
bool   check(u8 t) { return peek().type == t; }
Token& advance() { Token& t = g_toks[g_cur]; if (g_cur < g_ntoks - 1) ++g_cur; return t; }
bool   match(u8 t) { if (check(t)) { advance(); return true; } return false; }
void   consume(u8 t, const char* msg) { if (check(t)) advance(); else errorAt(peek().line, msg); }
void   skipNewlines() { while (check(T_NEWLINE)) advance(); }

// ------------------------------------------------------------------ expressions
void parseExpr();

void parseCall(int fi, int bid) {                    // after NAME '('
    int argc = 0;
    if (!check(T_RP)) { do { parseExpr(); ++argc; } while (match(T_COMMA)); }
    consume(T_RP, "expected ')'");
    if (bid >= 0) { emitOp(OP_BUILTIN); emitByte((u8)bid); emitByte((u8)argc); }
    else {
        if (g_fns[fi].arity != argc) { errorAt(peek().line, "wrong number of arguments"); return; }
        emitOp(OP_CALL); emitByte((u8)fi); emitByte((u8)argc);
    }
}

void parsePrimary() {
    if (g_hadError) return;
    Token t = advance();
    switch (t.type) {
        case T_NUMINT: emitConst(vInt(t.num)); break;
        case T_NUMFLT: emitConst(vFlt(t.num)); break;
        case T_STR: { char* s = dupStrEsc(t.start, t.len); emitConst(vStr(s)); } break;
        case T_TRUE: emitOp(OP_TRUE); break;
        case T_FALSE: emitOp(OP_FALSE); break;
        case T_NONE_: emitOp(OP_NONE); break;
        case T_LP: parseExpr(); consume(T_RP, "expected ')'"); break;
        case T_LB: {                                 // list literal
            int n = 0;
            if (!check(T_RB)) { do { parseExpr(); ++n; } while (match(T_COMMA)); }
            consume(T_RB, "expected ']'");
            emitOp(OP_LIST); emitU16(n);
        } break;
        case T_NAME: {
            if (check(T_LP)) {                       // call or struct constructor
                advance();
                int bid = builtinId(t.start, t.len);
                int st = bid < 0 ? resolveStruct(t.start, t.len) : -1;
                if (st >= 0) {                       // Name(args) -> new struct instance
                    int argc = 0;
                    if (!check(T_RP)) { do { parseExpr(); ++argc; } while (match(T_COMMA)); }
                    consume(T_RP, "expected ')'");
                    if (argc > g_structs[st].nfields) { errorAt(t.line, "too many fields"); return; }
                    emitOp(OP_NEW_STRUCT); emitByte((u8)st); emitByte((u8)argc);
                } else {
                    int fi = resolveFn(t.start, t.len);
                    if (bid < 0 && fi < 0) { errorAt(t.line, "unknown function"); return; }
                    parseCall(fi, bid);
                }
            } else {                                 // variable
                int sl = resolveLocal(t.start, t.len);
                if (sl < 0) { errorAt(t.line, "unknown name"); return; }
                emitOp(OP_GET); emitByte((u8)sl);
            }
        } break;
        default: errorAt(t.line, "expected expression"); break;
    }
}

void parsePostfix() {                                // indexing a[i] and fields a.b
    parsePrimary();
    for (;;) {
        if (check(T_LB)) { advance(); parseExpr(); consume(T_RB, "expected ']'"); emitOp(OP_INDEX_GET); }
        else if (check(T_DOT)) { advance(); Token f = peek(); consume(T_NAME, "expected field name"); emitOp(OP_GET_FIELD); emitU16(fieldConst(f)); }
        else break;
    }
}
void parseUnary() {
    if (match(T_MINUS)) { parseUnary(); emitOp(OP_NEG); }
    else if (match(T_TILDE)) { parseUnary(); emitOp(OP_BNOT); }
    else parsePostfix();
}
void parseMul() { parseUnary(); while (check(T_STAR)||check(T_SLASH)||check(T_PERCENT)) { u8 o=advance().type; parseUnary(); emitOp(o==T_STAR?OP_MUL:o==T_SLASH?OP_DIV:OP_MOD); } }
void parseAdd() { parseMul(); while (check(T_PLUS)||check(T_MINUS)) { u8 o=advance().type; parseMul(); emitOp(o==T_PLUS?OP_ADD:OP_SUB); } }
void parseShift() { parseAdd(); while (check(T_SHL)||check(T_SHR)) { u8 o=advance().type; parseAdd(); emitOp(o==T_SHL?OP_SHL:OP_SHR); } }
void parseBAnd() { parseShift(); while (check(T_AMP)) { advance(); parseShift(); emitOp(OP_BAND); } }
void parseBXor() { parseBAnd(); while (check(T_CARET)) { advance(); parseBAnd(); emitOp(OP_BXOR); } }
void parseBOr()  { parseBXor(); while (check(T_PIPE)) { advance(); parseBXor(); emitOp(OP_BOR); } }
void parseCmp() {
    parseBOr();
    while (check(T_EQ)||check(T_NE)||check(T_LT)||check(T_GT)||check(T_LE)||check(T_GE)) {
        u8 o = advance().type; parseBOr();
        emitOp(o==T_EQ?OP_EQ:o==T_NE?OP_NE:o==T_LT?OP_LT:o==T_GT?OP_GT:o==T_LE?OP_LE:OP_GE);
    }
}
void parseNot() { if (match(T_NOT)) { parseNot(); emitOp(OP_NOT); } else parseCmp(); }
void parseAnd() { parseNot(); while (check(T_AND)) { advance(); int j = emitJump(OP_JMP_F_KEEP); emitOp(OP_POP); parseNot(); patchJump(j); } }
void parseOr()  { parseAnd(); while (check(T_OR)) { advance(); int j = emitJump(OP_JMP_T_KEEP); emitOp(OP_POP); parseAnd(); patchJump(j); } }
void parseExpr() { parseOr(); }

// ------------------------------------------------------------------ statements
void parseBlock();
void parseStatement();

// True if the current statement is an assignment (top-level '=' before newline).
bool stmtIsAssign() {
    int depth = 0;
    for (int i = g_cur; i < g_ntoks; ++i) {
        u8 t = g_toks[i].type;
        if (t == T_LP || t == T_LB) ++depth;
        else if (t == T_RP || t == T_RB) --depth;
        else if (depth == 0 && t == T_ASSIGN) return true;
        else if (t == T_NEWLINE || t == T_EOF) return false;
    }
    return false;
}

// Compile an assignment: target is NAME followed by a chain of [expr] / .field.
// All but the last accessor leave the container on the stack; the last accessor
// plus '=' plus value performs STORE / INDEX_SET / SET_FIELD.
void compileAssignChain() {
    Token base = advance();                               // NAME
    if (base.type != T_NAME) { errorAt(base.line, "invalid assignment target"); return; }
    if (check(T_ASSIGN)) {                                // simple: name = expr
        advance(); parseExpr();
        int sl = ensureLocal(base.start, base.len);
        emitOp(OP_STORE); emitByte((u8)sl);
        return;
    }
    int sl = resolveLocal(base.start, base.len);
    if (sl < 0) { errorAt(base.line, "unknown name"); return; }
    emitOp(OP_GET); emitByte((u8)sl);                     // container on stack
    for (;;) {
        if (check(T_LB)) {
            advance(); parseExpr(); consume(T_RB, "expected ']'");
            if (check(T_ASSIGN)) { advance(); parseExpr(); emitOp(OP_INDEX_SET); return; }
            emitOp(OP_INDEX_GET);
        } else if (check(T_DOT)) {
            advance(); Token f = peek(); consume(T_NAME, "expected field name");
            if (check(T_ASSIGN)) { advance(); parseExpr(); emitOp(OP_SET_FIELD); emitU16(fieldConst(f)); return; }
            emitOp(OP_GET_FIELD); emitU16(fieldConst(f));
        } else { errorAt(peek().line, "invalid assignment target"); return; }
    }
}

void parseSimple() {
    if (match(T_RETURN)) {
        if (check(T_NEWLINE)) emitOp(OP_NONE); else parseExpr();
        emitOp(OP_RET);
    } else if (match(T_BREAK)) {
        if (g_nloops == 0) { errorAt(peek().line, "break outside loop"); return; }
        Loop& L = g_loops[g_nloops - 1]; if (L.nbreak < PATCH_MAX) L.breakPatch[L.nbreak++] = emitJump(OP_JMP);
    } else if (match(T_CONTINUE)) {
        if (g_nloops == 0) { errorAt(peek().line, "continue outside loop"); return; }
        Loop& L = g_loops[g_nloops - 1]; if (L.ncont < PATCH_MAX) L.contPatch[L.ncont++] = emitJump(OP_JMP);
    } else if (match(T_PASS)) {
        // no-op
    } else if (stmtIsAssign()) {
        compileAssignChain();
    } else {
        parseExpr();
        emitOp(OP_POP);
    }
}

void parseIf() {
    parseExpr(); consume(T_COLON, "expected ':'");
    int thenJ = emitJump(OP_JMP_FALSE);
    parseBlock();
    int endJumps[64]; int ne = 0;
    endJumps[ne++] = emitJump(OP_JMP);
    patchJump(thenJ);
    while (check(T_ELIF)) {
        advance(); parseExpr(); consume(T_COLON, "expected ':'");
        int j = emitJump(OP_JMP_FALSE);
        parseBlock();
        if (ne < 64) endJumps[ne++] = emitJump(OP_JMP);
        patchJump(j);
    }
    if (match(T_ELSE)) { consume(T_COLON, "expected ':'"); parseBlock(); }
    for (int i = 0; i < ne; ++i) patchJump(endJumps[i]);
}

void beginLoop(int contTok) { Loop& L = g_loops[g_nloops++]; L.contTok = contTok; L.nbreak = 0; L.ncont = 0; }
void endLoopBreaks() { Loop& L = g_loops[--g_nloops]; for (int i = 0; i < L.nbreak; ++i) patchJump(L.breakPatch[i]); }

void parseWhile() {
    int start = (int)g_code->len;
    parseExpr(); consume(T_COLON, "expected ':'");
    int exitJ = emitJump(OP_JMP_FALSE);
    beginLoop(0);
    parseBlock();
    Loop& L = g_loops[g_nloops - 1];
    for (int i = 0; i < L.ncont; ++i) patchJumpTo(L.contPatch[i], (int)g_code->len);  // continue -> back to cond
    emitLoopTo(start);
    endLoopBreaks();
    patchJump(exitJ);
}

void parseFor() {
    // for NAME in EXPR:  -> desugar over a list using hidden slots
    Token var = peek(); consume(T_NAME, "expected loop variable");
    consume(T_IN, "expected 'in'");
    int slIter = addLocal("$iter", 5);
    int slIdx  = addLocal("$idx", 4);
    int slVar  = ensureLocal(var.start, var.len);
    parseExpr(); emitOp(OP_STORE); emitByte((u8)slIter);               // $iter = expr
    emitConst(vInt(0)); emitOp(OP_STORE); emitByte((u8)slIdx);         // $idx = 0
    consume(T_COLON, "expected ':'");
    int start = (int)g_code->len;
    emitOp(OP_GET); emitByte((u8)slIdx);
    emitOp(OP_GET); emitByte((u8)slIter); emitOp(OP_LEN);
    emitOp(OP_LT);
    int exitJ = emitJump(OP_JMP_FALSE);
    emitOp(OP_GET); emitByte((u8)slIter);
    emitOp(OP_GET); emitByte((u8)slIdx); emitOp(OP_INDEX_GET);
    emitOp(OP_STORE); emitByte((u8)slVar);                              // var = iter[idx]
    beginLoop(0);
    parseBlock();
    Loop& L = g_loops[g_nloops - 1];
    int contTarget = (int)g_code->len;
    for (int i = 0; i < L.ncont; ++i) patchJumpTo(L.contPatch[i], contTarget);
    emitOp(OP_GET); emitByte((u8)slIdx); emitConst(vInt(1)); emitOp(OP_ADD);
    emitOp(OP_STORE); emitByte((u8)slIdx);
    emitLoopTo(start);
    endLoopBreaks();
    patchJump(exitJ);
}

void parseStatement() {
    if (g_hadError) return;
    if (check(T_IF)) { advance(); parseIf(); return; }
    if (check(T_WHILE)) { advance(); parseWhile(); return; }
    if (check(T_FOR)) { advance(); parseFor(); return; }
    if (check(T_DEF)) { errorAt(peek().line, "nested functions are not supported"); return; }
    parseSimple();
    consume(T_NEWLINE, "expected newline");
    skipNewlines();
}

void parseBlock() {
    consume(T_NEWLINE, "expected newline before block");
    skipNewlines();
    consume(T_INDENT, "expected indented block");
    while (!check(T_DEDENT) && !check(T_EOF)) parseStatement();
    consume(T_DEDENT, "expected end of block");
}

// Skip a top-level declaration block (def/struct: header + its block).
void skipDecl() {
    advance();                                           // 'def' or 'struct'
    while (!check(T_NEWLINE) && !check(T_EOF)) advance();
    skipNewlines();
    if (check(T_INDENT)) {
        int depth = 0; advance(); depth = 1;
        while (depth > 0 && !check(T_EOF)) {
            if (check(T_INDENT)) ++depth; else if (check(T_DEDENT)) --depth;
            advance();
        }
    }
}

// Pass A0: register top-level struct types and their fields.
void registerStructs() {
    int depth = 0;
    for (int i = 0; i < g_ntoks && g_toks[i].type != T_EOF; ++i) {
        if (g_toks[i].type == T_INDENT) { ++depth; continue; }
        if (g_toks[i].type == T_DEDENT) { --depth; continue; }
        if (depth == 0 && g_toks[i].type == T_STRUCT && g_toks[i+1].type == T_NAME) {
            if (g_nstructs >= MAX_STRUCTS) { errorAt(g_toks[i].line, "too many structs"); return; }
            StructType& s = g_structs[g_nstructs];
            s.name = g_toks[i+1].start; s.nameLen = g_toks[i+1].len; s.nfields = 0;
            // fields: NAME tokens between the block's INDENT and matching DEDENT
            int j = i + 2;
            while (j < g_ntoks && g_toks[j].type != T_INDENT && g_toks[j].type != T_EOF) ++j;
            if (g_toks[j].type == T_INDENT) {
                int d = 0; ++j; d = 1;
                while (d > 0 && j < g_ntoks && g_toks[j].type != T_EOF) {
                    if (g_toks[j].type == T_INDENT) ++d;
                    else if (g_toks[j].type == T_DEDENT) --d;
                    else if (d == 1 && g_toks[j].type == T_NAME && s.nfields < 32) {
                        s.fname[s.nfields] = g_toks[j].start; s.flen[s.nfields] = g_toks[j].len; ++s.nfields;
                    }
                    ++j;
                }
            }
            ++g_nstructs;
        }
    }
}

// Pass A: register top-level functions.
void registerFunctions() {
    int depth = 0;
    for (int i = 0; i < g_ntoks && g_toks[i].type != T_EOF; ++i) {
        if (g_toks[i].type == T_INDENT) { ++depth; continue; }
        if (g_toks[i].type == T_DEDENT) { --depth; continue; }
        if (depth == 0 && g_toks[i].type == T_DEF && g_toks[i+1].type == T_NAME) {
            if (g_nfns >= MAX_FUNCS) { errorAt(g_toks[i].line, "too many functions"); return; }
            Fn& f = g_fns[g_nfns];
            f.name = g_toks[i+1].start; f.nameLen = g_toks[i+1].len;
            f.startTok = i; f.code = Buf{ nullptr, 0, 0 }; f.nLocals = 0;
            int j = i + 2, arity = 0;
            if (g_toks[j].type == T_LP) {
                ++j;
                if (g_toks[j].type != T_RP) { arity = 1; while (g_toks[j].type != T_RP && g_toks[j].type != T_EOF) { if (g_toks[j].type == T_COMMA) ++arity; ++j; } }
            }
            f.arity = (u8)arity;
            ++g_nfns;
        }
    }
}

void compileFunction(int idx) {
    g_cf = &g_fns[idx]; g_code = &g_cf->code;
    g_nlocals = 0; g_nloops = 0;
    g_cur = g_cf->startTok;
    consume(T_DEF, "def"); consume(T_NAME, "name");
    consume(T_LP, "expected '('");
    if (!check(T_RP)) { do { Token p = peek(); consume(T_NAME, "expected parameter"); addLocal(p.start, p.len); } while (match(T_COMMA)); }
    consume(T_RP, "expected ')'"); consume(T_COLON, "expected ':'");
    parseBlock();
    emitOp(OP_NONE); emitOp(OP_RET);
    g_cf->nLocals = g_nlocals;
}

void compileMain() {
    g_cf = nullptr; g_code = &g_main;
    g_nlocals = 0; g_nloops = 0;
    g_cur = 0;
    while (!check(T_EOF)) {
        skipNewlines();
        if (check(T_EOF)) break;
        if (check(T_DEF) || check(T_STRUCT)) { skipDecl(); continue; }
        parseStatement();
    }
    emitOp(OP_NONE); emitOp(OP_RET);
    g_mainLocals = g_nlocals;
}

bool compileAll(const char* src) {
    if (!lex(src)) { emit_("out of memory (tokens)\n"); return false; }
    registerStructs();
    registerFunctions();
    if (g_hadError) return false;
    for (int i = 0; i < g_nfns && !g_hadError; ++i) compileFunction(i);
    if (g_hadError) return false;
    compileMain();
    return !g_hadError;
}

// ------------------------------------------------------------------ value -> string
void valToStr(const Value& v, char* out, int cap);
void listToStr(List* L, char* out, int cap) {
    int o = 0; out[o++] = '[';
    for (int i = 0; i < (L ? L->len : 0) && o < cap - 2; ++i) {
        if (i) { out[o++] = ','; out[o++] = ' '; }
        char tmp[64]; valToStr(L->items[i], tmp, sizeof(tmp));
        for (int k = 0; tmp[k] && o < cap - 2; ++k) out[o++] = tmp[k];
    }
    out[o++] = ']'; out[o] = 0;
}
void valToStr(const Value& v, char* out, int cap) {
    if (v.t == V_STR) { int i = 0; const char* s = v.s ? v.s : ""; while (s[i] && i < cap-1) { out[i]=s[i]; ++i; } out[i]=0; }
    else if (v.t == V_INT) i64ToStr(v.i, out);
    else if (v.t == V_FLT) fpToStr(v.i, out);
    else if (v.t == V_BOOL) { const char* s = v.i ? "True" : "False"; int i=0; while (s[i]) { out[i]=s[i]; ++i; } out[i]=0; }
    else if (v.t == V_LIST) listToStr(v.l, out, cap);
    else if (v.t == V_STRUCT) {
        int o = 0; StructType& s = g_structs[v.l->typeId];
        for (int k = 0; k < s.nameLen && o < cap-2; ++k) out[o++] = s.name[k];
        out[o++] = '(';
        for (int i = 0; i < s.nfields && o < cap-2; ++i) {
            if (i) { out[o++] = ','; out[o++] = ' '; }
            for (int k = 0; k < s.flen[i] && o < cap-2; ++k) out[o++] = s.fname[i][k];
            out[o++] = '=';
            char tmp[48]; valToStr(v.l->items[i], tmp, sizeof(tmp));
            for (int k = 0; tmp[k] && o < cap-2; ++k) out[o++] = tmp[k];
        }
        out[o++] = ')'; out[o] = 0;
    }
    else { const char* s = "None"; int i=0; while (s[i]) { out[i]=s[i]; ++i; } out[i]=0; }
}

// ------------------------------------------------------------------ VM
struct Frame { Fn* fn; u32 ip; int base; };
Value g_stack[STACK_MAX]; int g_sp = 0;
Frame g_frames[FRAMES_MAX]; int g_fp = 0;

// ---- cooperative stepper state ----
int  g_status = YS_IDLE;
int  g_suspend = 0;             // 0 none, 1 time (sleep), 2 input
u64  g_wakeTick = 0;
int  g_budget = 0;
bool g_yielded = false;
bool g_inputReady = false;
char g_inputBuf[256];
char* g_srcCopy = nullptr;      // persistent copy of source (tokens point into it)
constexpr int EVQ = 128;
struct Ev { int type, a, b; };
Ev   g_evq[EVQ]; int g_evh = 0, g_evt = 0;
void evPush(int type, int a, int b) { int n = (g_evh + 1) % EVQ; if (n == g_evt) return; g_evq[g_evh] = { type, a, b }; g_evh = n; }
bool evPop(Ev& e) { if (g_evt == g_evh) return false; e = g_evq[g_evt]; g_evt = (g_evt + 1) % EVQ; return true; }

void push(Value v) { if (g_sp < STACK_MAX) g_stack[g_sp++] = v; }
Value pop() { return g_sp > 0 ? g_stack[--g_sp] : vNone(); }

bool truthy(const Value& v) {
    if (v.t == V_NONE) return false;
    if (v.t == V_BOOL || v.t == V_INT) return v.i != 0;
    if (v.t == V_FLT) return v.i != 0;
    if (v.t == V_STR) return v.s && v.s[0];
    if (v.t == V_LIST) return v.l && v.l->len;
    if (v.t == V_STRUCT) return true;
    return true;
}
Value concatStr(const Value& a, const Value& b) {
    char ba[128], bb[128]; valToStr(a, ba, sizeof(ba)); valToStr(b, bb, sizeof(bb));
    int la = slen(ba), lb = slen(bb);
    char* r = static_cast<char*>(heap::kmalloc(la + lb + 1));
    if (!r) return vStr("");
    for (int i = 0; i < la; ++i) r[i] = ba[i];
    for (int i = 0; i < lb; ++i) r[la + i] = bb[i];
    r[la + lb] = 0; track(r);
    return vStr(r);
}
bool valEq(const Value& a, const Value& b) {
    if (isNum(a) && isNum(b)) {
        if (a.t == V_FLT || b.t == V_FLT) return toFP(a) == toFP(b);
        return a.i == b.i;
    }
    if (a.t != b.t) return false;
    if (a.t == V_NONE) return true;
    if (a.t == V_STR) { const char* x=a.s?a.s:""; const char* y=b.s?b.s:""; int i=0; while (x[i]&&x[i]==y[i]) ++i; return x[i]==y[i]; }
    if (a.t == V_LIST || a.t == V_STRUCT) return a.l == b.l;
    return false;
}
bool g_rterr = false;
bool rt(const char* m) { emit_("runtime error: "); emit_(m); emit_("\n"); g_rterr = true; return false; }

// builtins; returns pushed value via stack. argc args are on stack (top = last).
bool doBuiltin(int id, int argc) {
    Value a0 = argc > 0 ? g_stack[g_sp - argc] : vNone();
    switch (id) {
        case 0: { // print
            char line[512]; int o = 0;
            for (int i = 0; i < argc; ++i) { if (i && o < 510) line[o++] = ' ';
                char tmp[256]; valToStr(g_stack[g_sp - argc + i], tmp, sizeof(tmp));
                for (int k = 0; tmp[k] && o < 510; ++k) line[o++] = tmp[k]; }
            line[o] = 0; g_sp -= argc; emit_(line); emit_("\n"); push(vNone());
        } break;
        case 1: { // len
            if (argc != 1) return rt("len() takes 1 argument");
            i64 n = a0.t == V_STR ? slen(a0.s ? a0.s : "") : a0.t == V_LIST ? (a0.l ? a0.l->len : 0) : 0;
            g_sp -= argc; push(vInt(n));
        } break;
        case 2: { char tmp[256]; valToStr(a0, tmp, sizeof(tmp)); g_sp -= argc; push(vStr(dupStr(tmp, slen(tmp)))); } break; // str
        case 3: { // int
            i64 r = 0;
            if (a0.t == V_FLT) r = a0.i >> FP; else if (a0.t == V_INT || a0.t == V_BOOL) r = a0.i;
            else if (a0.t == V_STR) { const char* s = a0.s ? a0.s : ""; bool neg = *s=='-'; if (neg||*s=='+') ++s; while (*s>='0'&&*s<='9') { r = r*10 + (*s-'0'); ++s; } if (neg) r=-r; }
            g_sp -= argc; push(vInt(r));
        } break;
        case 4: { // float
            i64 r = 0;
            if (a0.t == V_FLT) r = a0.i; else if (a0.t == V_INT || a0.t == V_BOOL) r = a0.i << FP;
            g_sp -= argc; push(vFlt(r));
        } break;
        case 5: { // range(n) | range(a,b) | range(a,b,step)
            i64 lo = 0, hi = 0, step = 1;
            if (argc == 1) hi = a0.i; else if (argc >= 2) { lo = g_stack[g_sp-argc].i; hi = g_stack[g_sp-argc+1].i; if (argc >= 3) step = g_stack[g_sp-argc+2].i; }
            if (step == 0) return rt("range() step must not be zero");
            List* L = newList(8); int guard = 0;
            if (step > 0) for (i64 x = lo; x < hi; x += step) { if (++guard > RANGE_CAP) return rt("range() too large"); listPush(L, vInt(x)); }
            else for (i64 x = lo; x > hi; x += step) { if (++guard > RANGE_CAP) return rt("range() too large"); listPush(L, vInt(x)); }
            g_sp -= argc; push(vList(L));
        } break;
        case 6: { // append(list, x)
            if (argc != 2) return rt("append() takes 2 arguments");
            Value lst = g_stack[g_sp-argc]; Value x = g_stack[g_sp-argc+1];
            if (lst.t != V_LIST) return rt("append() needs a list");
            listPush(lst.l, x); g_sp -= argc; push(vNone());
        } break;
        case 7: { i64 r; if (a0.t==V_FLT) r = a0.i<0?-a0.i:a0.i; else r = a0.i<0?-a0.i:a0.i; g_sp -= argc; push(a0.t==V_FLT?vFlt(r):vInt(r)); } break; // abs
        case 8: {                                          // input([prompt]) - suspends until a line arrives
            if (argc >= 1 && a0.t == V_STR) emit_(a0.s);   // optional prompt
            g_sp -= argc; g_suspend = 2;                   // resumed by runStep pushing the line
        } break;
        case 9: { bool b = truthy(a0); g_sp -= argc; push(vBool(b)); } break; // bool
        case 10: { char* s = static_cast<char*>(heap::kmalloc(2)); s[0]=(char)(a0.i & 0x7F); s[1]=0; track(s); g_sp -= argc; push(vStr(s)); } break; // chr
        case 11: { i64 r = (a0.t==V_STR && a0.s) ? (u8)a0.s[0] : 0; g_sp -= argc; push(vInt(r)); } break; // ord

        // ---- system library (host) ----
        case 12: { u64 addr = host::memAlloc((u64)a0.i); g_sp -= argc; push(vInt((i64)addr)); } break;     // alloc(n)
        case 13: { host::memFree((u64)a0.i); g_sp -= argc; push(vNone()); } break;                        // free(addr)
        case 14: case 15: case 16: {                                                                       // peek8/16/32
            int w = id==14?1:id==15?2:4; if (!host::memValid((u64)a0.i, w)) return rt("invalid memory read");
            i64 r = (i64)host::memPeek((u64)a0.i, w); g_sp -= argc; push(vInt(r));
        } break;
        case 17: case 18: case 19: {                                                                       // poke8/16/32
            int w = id==17?1:id==18?2:4; Value val = g_stack[g_sp-argc+1];
            if (!host::memValid((u64)a0.i, w)) return rt("invalid memory write");
            host::memPoke((u64)a0.i, w, (u64)val.i); g_sp -= argc; push(vNone());
        } break;
        case 20: {                                                                                         // open(path, mode)
            const char* path = a0.t==V_STR?a0.s:""; const char* m = (argc>1 && g_stack[g_sp-argc+1].t==V_STR)?g_stack[g_sp-argc+1].s:"r";
            int mode = m[0]=='w'?1:m[0]=='a'?2:0; int h = host::fileOpen(path, mode); g_sp -= argc; push(vInt(h));
        } break;
        case 21: {                                                                                         // read(handle) -> str
            char* buf = static_cast<char*>(heap::kmalloc(65536)); int n = buf?host::fileRead((int)a0.i, buf, 65536):0;
            Value r = vStr(dupStr(buf?buf:"", n>0?n:0)); if (buf) heap::kfree(buf); g_sp -= argc; push(r);
        } break;
        case 22: {                                                                                         // write(handle, str) -> bool
            Value d = argc>1?g_stack[g_sp-argc+1]:vStr(""); const char* s = d.t==V_STR?d.s:""; int ln = slen(s);
            bool ok = host::fileWrite((int)a0.i, s, ln); g_sp -= argc; push(vBool(ok));
        } break;
        case 23: { host::fileClose((int)a0.i); g_sp -= argc; push(vNone()); } break;                       // close(handle)
        case 24: {                                                                                         // read_file(path) -> str
            const char* path = a0.t==V_STR?a0.s:""; int h = host::fileOpen(path, 0);
            char* buf = static_cast<char*>(heap::kmalloc(65536)); int n = (h>=0 && buf)?host::fileRead(h, buf, 65536):0;
            if (h>=0) host::fileClose(h); Value r = vStr(dupStr(buf?buf:"", n>0?n:0)); if (buf) heap::kfree(buf);
            g_sp -= argc; push(r);
        } break;
        case 25: {                                                                                         // write_file(path, data) -> bool
            const char* path = a0.t==V_STR?a0.s:""; Value d = argc>1?g_stack[g_sp-argc+1]:vStr(""); const char* s = d.t==V_STR?d.s:""; int ln = slen(s);
            int h = host::fileOpen(path, 1); bool ok = false; if (h>=0) { ok = host::fileWrite(h, s, ln); host::fileClose(h); }
            g_sp -= argc; push(vBool(ok));
        } break;
        case 26: { g_sp -= argc; push(vInt((i64)host::ticks())); } break;                                  // ticks()
        case 27: { g_sp -= argc; push(vInt((i64)(host::ticks()/host::hz()))); } break;                     // uptime()
        case 28: {                                                                                         // sleep(ms) - suspends (UI keeps running)
            g_wakeTick = host::ticks() + ((u64)a0.i * host::hz()) / 1000;
            g_sp -= argc; g_suspend = 1;                   // resumed by runStep pushing None
        } break;
        case 29: {                                                                                         // window(title, w, h)
            const char* t = a0.t==V_STR?a0.s:"YScript"; int w = argc>1?(int)g_stack[g_sp-argc+1].i:640; int h = argc>2?(int)g_stack[g_sp-argc+2].i:400;
            host::winOpen(t, w, h); g_sp -= argc; push(vNone());
        } break;
        case 30: { host::winClear((u32)a0.i); g_sp -= argc; push(vNone()); } break;                        // gfx_clear(color)
        case 31: {                                                                                         // gfx_rect(x,y,w,h,color)
            int x=(int)a0.i, y=argc>1?(int)g_stack[g_sp-argc+1].i:0, w=argc>2?(int)g_stack[g_sp-argc+2].i:0, h=argc>3?(int)g_stack[g_sp-argc+3].i:0; u32 c=argc>4?(u32)g_stack[g_sp-argc+4].i:0xFFFFFF;
            host::winRect(x,y,w,h,c); g_sp -= argc; push(vNone());
        } break;
        case 32: {                                                                                         // gfx_pixel(x,y,color)
            int x=(int)a0.i, y=argc>1?(int)g_stack[g_sp-argc+1].i:0; u32 c=argc>2?(u32)g_stack[g_sp-argc+2].i:0xFFFFFF;
            host::winPixel(x,y,c); g_sp -= argc; push(vNone());
        } break;
        case 33: {                                                                                         // gfx_line(x0,y0,x1,y1,color)
            int x0=(int)a0.i,y0=argc>1?(int)g_stack[g_sp-argc+1].i:0,x1=argc>2?(int)g_stack[g_sp-argc+2].i:0,y1=argc>3?(int)g_stack[g_sp-argc+3].i:0; u32 c=argc>4?(u32)g_stack[g_sp-argc+4].i:0xFFFFFF;
            host::winLine(x0,y0,x1,y1,c); g_sp -= argc; push(vNone());
        } break;
        case 34: {                                                                                         // gfx_text(x,y,str,color)
            int x=(int)a0.i, y=argc>1?(int)g_stack[g_sp-argc+1].i:0; const char* s=argc>2&&g_stack[g_sp-argc+2].t==V_STR?g_stack[g_sp-argc+2].s:""; u32 c=argc>3?(u32)g_stack[g_sp-argc+3].i:0xFFFFFF;
            host::winText(x,y,s,c); g_sp -= argc; push(vNone());
        } break;
        case 35: { host::winFlush(); g_sp -= argc; push(vNone()); } break;                                 // gfx_flush()
        case 36: { Ev e; bool ev = evPop(e); g_sp -= argc;                                                 // poll_event() -> [type,a,b] or None
                   if (!ev) push(vNone()); else { List* L=newList(3); listPush(L,vInt(e.type)); listPush(L,vInt(e.a)); listPush(L,vInt(e.b)); push(vList(L)); } } break;
        case 37: {                                                                                         // syscall(n,a,b,c,d)
            i64 n=a0.i, a=argc>1?g_stack[g_sp-argc+1].i:0, b=argc>2?g_stack[g_sp-argc+2].i:0, cc=argc>3?g_stack[g_sp-argc+3].i:0, dd=argc>4?g_stack[g_sp-argc+4].i:0;
            i64 r = host::rawSyscall(n,a,b,cc,dd); g_sp -= argc; push(vInt(r));
        } break;
        case 38: {                                                                                         // hex(n) -> "0x..."
            char b[24]; b[0]='0'; b[1]='x'; u64 v=(u64)a0.i; int o=2; char t[20]; int tn=0; if(!v) t[tn++]='0'; while(v){ int d=v&0xF; t[tn++]=(char)(d<10?'0'+d:'a'+d-10); v>>=4; } while(tn) b[o++]=t[--tn]; b[o]=0;
            g_sp -= argc; push(vStr(dupStr(b, o)));
        } break;
        case 39: {                                                                                         // rgb(r,g,b) -> color int
            i64 r=a0.i&0xFF, g=argc>1?g_stack[g_sp-argc+1].i&0xFF:0, bl=argc>2?g_stack[g_sp-argc+2].i&0xFF:0;
            g_sp -= argc; push(vInt((r<<16)|(g<<8)|bl));
        } break;
        default: return rt("unknown builtin");
    }
    return true;
}

Fn g_mainFn;   // synthetic function wrapping the top-level program

void execSetup() {
    g_sp = 0; g_fp = 0; g_rterr = false;
    g_suspend = 0; g_yielded = false; g_inputReady = false; g_evh = g_evt = 0;
    g_mainFn.name = "main"; g_mainFn.nameLen = 4; g_mainFn.arity = 0;
    g_mainFn.nLocals = g_mainLocals; g_mainFn.startTok = 0; g_mainFn.code = g_main;
    g_frames[g_fp++] = { &g_mainFn, 0, 0 };
    for (int i = 0; i < g_mainFn.nLocals; ++i) push(vNone());
}

// Run up to g_budget instructions. Returns true when the program finished, false
// on error; if it yielded (budget exhausted / sleep / input) sets g_yielded and
// g_status and returns false - the caller checks g_yielded first.
bool execLoop() {
    for (;;) {
        if (g_budget-- <= 0) { g_yielded = true; g_status = YS_RUNNING; return false; }
        Frame& fr = g_frames[g_fp - 1];
        u8* code = fr.fn->code.d;
        Op op = (Op)code[fr.ip++];
        auto rdU16 = [&]() { int v = code[fr.ip] | (code[fr.ip+1] << 8); fr.ip += 2; return v; };
        auto rdI16 = [&]() { i16 v = (i16)(code[fr.ip] | (code[fr.ip+1] << 8)); fr.ip += 2; return (int)v; };

        switch (op) {
            case OP_CONST: push(g_consts[rdU16()]); break;
            case OP_NONE: push(vNone()); break;
            case OP_TRUE: push(vBool(true)); break;
            case OP_FALSE: push(vBool(false)); break;
            case OP_GET: { u8 s = code[fr.ip++]; push(g_stack[fr.base + s]); } break;
            case OP_STORE: { u8 s = code[fr.ip++]; g_stack[fr.base + s] = pop(); } break;
            case OP_POP: pop(); break;
            case OP_LIST: { int n = rdU16(); List* L = newList(n > 0 ? n : 4); for (int k = 0; k < n; ++k) L->items[k] = g_stack[g_sp - n + k]; L->len = n; g_sp -= n; push(vList(L)); } break;
            case OP_LEN: { Value v = pop(); i64 n = v.t==V_STR?slen(v.s?v.s:""):v.t==V_LIST?(v.l?v.l->len:0):0; push(vInt(n)); } break;
            case OP_INDEX_GET: {
                Value idx = pop(), c = pop();
                if (c.t == V_LIST) { if (!c.l || idx.i < 0 || idx.i >= c.l->len) return rt("list index out of range"); push(c.l->items[idx.i]); }
                else if (c.t == V_STR) { int n = slen(c.s?c.s:""); if (idx.i < 0 || idx.i >= n) return rt("string index out of range"); char* ch = static_cast<char*>(heap::kmalloc(2)); ch[0]=c.s[idx.i]; ch[1]=0; track(ch); push(vStr(ch)); }
                else return rt("value is not indexable");
            } break;
            case OP_INDEX_SET: {
                Value val = pop(), idx = pop(), c = pop();
                if (c.t != V_LIST || !c.l) return rt("cannot index-assign");
                if (idx.i < 0 || idx.i >= c.l->len) return rt("list index out of range");
                c.l->items[idx.i] = val;
            } break;
            case OP_ADD: {
                Value b = pop(), a = pop();
                if (a.t == V_STR || b.t == V_STR) push(concatStr(a, b));
                else if (a.t == V_LIST && b.t == V_LIST) { List* L = newList(a.l->len + b.l->len + 1); for (int i=0;i<a.l->len;++i) listPush(L,a.l->items[i]); for (int i=0;i<b.l->len;++i) listPush(L,b.l->items[i]); push(vList(L)); }
                else if (isNum(a) && isNum(b)) { if (a.t==V_FLT||b.t==V_FLT) push(vFlt(toFP(a)+toFP(b))); else push(vInt(a.i+b.i)); }
                else return rt("cannot add these values");
            } break;
            case OP_SUB: case OP_MUL: case OP_DIV: case OP_MOD: {
                Value b = pop(), a = pop();
                if (!isNum(a) || !isNum(b)) return rt("arithmetic needs numbers");
                bool fl = (a.t == V_FLT || b.t == V_FLT);
                if (op == OP_SUB) push(fl ? vFlt(toFP(a)-toFP(b)) : vInt(a.i-b.i));
                else if (op == OP_MUL) push(fl ? vFlt((toFP(a)*toFP(b))>>FP) : vInt(a.i*b.i));
                else if (op == OP_DIV) { if (fl) { i64 bb = toFP(b); if (!bb) return rt("division by zero"); push(vFlt((toFP(a)<<FP)/bb)); } else { if (!b.i) return rt("division by zero"); push(vInt(a.i/b.i)); } }
                else { if (fl) return rt("modulo needs integers"); if (!b.i) return rt("modulo by zero"); push(vInt(a.i % b.i)); }
            } break;
            case OP_NEG: { Value a = pop(); if (!isNum(a)) return rt("unary minus needs a number"); push(a.t==V_FLT?vFlt(-a.i):vInt(-a.i)); } break;
            case OP_BNOT: { Value a = pop(); if (a.t!=V_INT&&a.t!=V_BOOL) return rt("~ needs an integer"); push(vInt(~a.i)); } break;
            case OP_BAND: case OP_BOR: case OP_BXOR: case OP_SHL: case OP_SHR: {
                Value b = pop(), a = pop();
                if ((a.t!=V_INT&&a.t!=V_BOOL)||(b.t!=V_INT&&b.t!=V_BOOL)) return rt("bitwise op needs integers");
                i64 r = op==OP_BAND?a.i&b.i:op==OP_BOR?a.i|b.i:op==OP_BXOR?a.i^b.i:op==OP_SHL?a.i<<b.i:a.i>>b.i;
                push(vInt(r));
            } break;
            case OP_EQ: { Value b=pop(),a=pop(); push(vBool(valEq(a,b))); } break;
            case OP_NE: { Value b=pop(),a=pop(); push(vBool(!valEq(a,b))); } break;
            case OP_LT: case OP_GT: case OP_LE: case OP_GE: {
                Value b = pop(), a = pop();
                if (!isNum(a) || !isNum(b)) return rt("comparison needs numbers");
                i64 x = toFP(a), y = toFP(b);
                bool r = op==OP_LT?x<y:op==OP_GT?x>y:op==OP_LE?x<=y:x>=y;
                push(vBool(r));
            } break;
            case OP_NOT: push(vBool(!truthy(pop()))); break;
            case OP_JMP: { int off = rdI16(); fr.ip += off; } break;
            case OP_JMP_FALSE: { int off = rdI16(); if (!truthy(pop())) fr.ip += off; } break;
            case OP_JMP_F_KEEP: { int off = rdI16(); if (!truthy(g_stack[g_sp-1])) fr.ip += off; } break;
            case OP_JMP_T_KEEP: { int off = rdI16(); if (truthy(g_stack[g_sp-1])) fr.ip += off; } break;
            case OP_LOOP: { int off = rdI16(); fr.ip -= off; } break;
            case OP_BUILTIN: {
                u8 id = code[fr.ip++]; u8 argc = code[fr.ip++];
                if (!doBuiltin(id, argc)) return false;
                if (g_suspend) { g_yielded = true; g_status = (g_suspend == 1) ? YS_WAIT_TIME : YS_WAIT_INPUT; return false; }
            } break;
            case OP_CALL: {
                u8 fi = code[fr.ip++]; u8 argc = code[fr.ip++];
                if (g_fp >= FRAMES_MAX) return rt("call stack overflow (deep recursion?)");
                Fn* fn = &g_fns[fi];
                int base = g_sp - argc;
                g_frames[g_fp++] = { fn, 0, base };
                for (int i = argc; i < fn->nLocals; ++i) push(vNone());  // reserve remaining locals
            } break;
            case OP_RET: {
                Value r = pop();
                int base = g_frames[g_fp-1].base;
                --g_fp; g_sp = base;
                if (g_fp == 0) return true;
                push(r);
            } break;
            case OP_NEW_STRUCT: {
                u8 typeId = code[fr.ip++]; u8 argc = code[fr.ip++];
                int nf = g_structs[typeId].nfields;
                List* L = newList(nf > 0 ? nf : 1); L->typeId = typeId;
                for (int k = 0; k < nf; ++k) L->items[k] = (k < argc) ? g_stack[g_sp - argc + k] : vNone();
                L->len = nf; g_sp -= argc; push(vStruct(L));
            } break;
            case OP_GET_FIELD: {
                int ci = rdU16(); Value v = pop();
                if (v.t != V_STRUCT || !v.l) return rt("field access on non-struct");
                const char* fn = g_consts[ci].s; int idx = fieldIndex(v.l->typeId, fn, slen(fn));
                if (idx < 0) return rt("no such field");
                push(v.l->items[idx]);
            } break;
            case OP_SET_FIELD: {
                int ci = rdU16(); Value val = pop(); Value v = pop();
                if (v.t != V_STRUCT || !v.l) return rt("field assign on non-struct");
                const char* fn = g_consts[ci].s; int idx = fieldIndex(v.l->typeId, fn, slen(fn));
                if (idx < 0) return rt("no such field");
                v.l->items[idx] = val;
            } break;
            default: return rt("bad instruction");
        }
    }
}

// Execute a slice; returns a YS_* status.
int stepVM(int budget) {
    g_budget = budget; g_yielded = false;
    bool done = execLoop();
    if (g_yielded) return g_status;          // WAIT_TIME / WAIT_INPUT / RUNNING(budget)
    return done ? YS_DONE : YS_ERROR;
}

constexpr int STEP_BUDGET = 200000;

void finishRun() { host::scriptEnd(); freeAll(); if (g_srcCopy) { heap::kfree(g_srcCopy); g_srcCopy = nullptr; } g_status = YS_IDLE; }

} // namespace

// ------------------------------------------------------------------ public API
bool check(const char* src, Out out) {
    g_out = out; resetAll();
    bool ok = compileAll(src);
    if (ok) emit_("OK: no syntax errors\n");
    freeAll();
    return ok;
}
bool run(const char* src, Out out) {
    // Blocking run (pumps the stepper to completion). Used for quick/non-interactive
    // callers; sleeps busy-wait, input() returns "".
    if (!runStart(src, out)) return false;
    for (;;) {
        int st = runStep();
        if (st == YS_DONE) return true;
        if (st == YS_ERROR) return false;
        if (st == YS_WAIT_INPUT) provideInput("");
        // YS_WAIT_TIME / YS_RUNNING: keep pumping
    }
}

bool runStart(const char* src, Out out) {
    g_out = out; resetAll();
    if (g_srcCopy) { heap::kfree(g_srcCopy); g_srcCopy = nullptr; }
    int n = slen(src);
    g_srcCopy = static_cast<char*>(heap::kmalloc(n + 1));
    if (!g_srcCopy) return false;
    for (int i = 0; i <= n; ++i) g_srcCopy[i] = src[i];
    if (!compileAll(g_srcCopy)) { freeAll(); heap::kfree(g_srcCopy); g_srcCopy = nullptr; g_status = YS_IDLE; return false; }
    host::scriptBegin();
    execSetup();
    g_status = YS_RUNNING;
    return true;
}

int runStep() {
    if (g_status == YS_WAIT_TIME) {
        if (host::ticks() < g_wakeTick) return YS_WAIT_TIME;
        g_suspend = 0; push(vNone()); g_status = YS_RUNNING;
    } else if (g_status == YS_WAIT_INPUT) {
        if (!g_inputReady) return YS_WAIT_INPUT;
        g_suspend = 0; g_inputReady = false; push(vStr(dupStr(g_inputBuf, slen(g_inputBuf)))); g_status = YS_RUNNING;
    }
    if (g_status != YS_RUNNING) return g_status;
    int st = stepVM(STEP_BUDGET);
    if (st == YS_DONE || st == YS_ERROR) { finishRun(); return st; }
    return st;
}

bool active() { return g_status == YS_RUNNING || g_status == YS_WAIT_INPUT || g_status == YS_WAIT_TIME; }
bool waitingInput() { return g_status == YS_WAIT_INPUT; }
void provideInput(const char* line) {
    int i = 0; for (; line[i] && i < (int)sizeof(g_inputBuf) - 1; ++i) g_inputBuf[i] = line[i];
    g_inputBuf[i] = 0; g_inputReady = true;
}
void postEvent(int type, int a, int b) { evPush(type, a, b); }
void stop() { if (active()) { emit_("\n[stopped]\n"); finishRun(); } }
bool compileInfo(const char* src, Out out) {
    g_out = out; resetAll();
    bool ok = compileAll(src);
    if (ok) {
        u32 total = g_main.len; for (int i = 0; i < g_nfns; ++i) total += g_fns[i].code.len;
        char b[16]; i64ToStr((i64)total, b);
        emit_("OK: compiled to "); emit_(b); emit_(" bytes of bytecode, functions: ");
        i64ToStr((i64)g_nfns, b); emit_(b); emit_("\n");
    }
    freeAll();
    return ok;
}

} // namespace yvak::lang
