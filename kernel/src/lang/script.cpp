// YvakOS - YScript implementation (see script.hpp).

#include "script.hpp"
#include "host.hpp"
#include "../types.h"
#include "../mem/heap.hpp"

namespace yvak::lang {
using namespace yvak;

namespace {
constexpr int  MAX_FUNCS   = 128;
constexpr int  MAX_LOCALS  = 128;
constexpr int  MAX_CONSTS  = 1024;
constexpr int  MAX_OBJS    = 8192;
constexpr int  STACK_MAX   = 2048;
constexpr int  FRAMES_MAX  = 128;
constexpr int  LOOP_MAX    = 32;
constexpr int  PATCH_MAX   = 256;
constexpr int  RANGE_CAP   = 1000000;

constexpr int  FP = 16;
constexpr i64  FP_ONE = (i64)1 << FP;

Out g_out = nullptr;
void emit_(const char* s) { if (g_out) g_out(s); }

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
void fpToStr(i64 v, char* out) {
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

enum VT : u8 { V_NONE, V_INT, V_FLT, V_BOOL, V_STR, V_LIST, V_STRUCT };
struct List;
struct Value { u8 t; i64 i; const char* s; List* l; };
struct List { Value* items; int len; int cap; int typeId; };

Value vNone()        { return { V_NONE, 0, nullptr, nullptr }; }
Value vInt(i64 x)    { return { V_INT,  x, nullptr, nullptr }; }
Value vFlt(i64 x)    { return { V_FLT,  x, nullptr, nullptr }; }
Value vBool(bool b)  { return { V_BOOL, b ? 1 : 0, nullptr, nullptr }; }
Value vStr(const char* s) { return { V_STR, 0, s, nullptr }; }
Value vList(List* p) { return { V_LIST, 0, nullptr, p }; }
Value vStruct(List* p) { return { V_STRUCT, 0, nullptr, p }; }

i64 toFP(const Value& v) { return v.t == V_FLT ? v.i : (v.i << FP); }
bool isNum(const Value& v) { return v.t == V_INT || v.t == V_FLT || v.t == V_BOOL; }

void*  g_objs[MAX_OBJS]; int g_nobjs = 0;
void track(void* p) { if (p && g_nobjs < MAX_OBJS) g_objs[g_nobjs++] = p; }

char* dupStr(const char* s, int len) {
    char* p = static_cast<char*>(heap::kmalloc(len + 1));
    if (!p) return nullptr;
    for (int i = 0; i < len; ++i) p[i] = s[i];
    p[len] = 0; track(p); return p;
}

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
        // Старый массив уже записан в учёт объектов: подменяем его там, иначе в конце
        // программы он освободился бы второй раз.
        bool replaced = false;
        for (int k = g_nobjs - 1; k >= 0 && !replaced; --k) if (g_objs[k] == L->items) { g_objs[k] = ni; replaced = true; }
        heap::kfree(L->items); L->items = ni; L->cap = nc;
        if (!replaced) track(ni);
    }
    L->items[L->len++] = v;
}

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
    int bracket = 0;
    const char* p = src;
    bool atLineStart = true;

    while (*p) {
        if (atLineStart && bracket == 0) {
            const char* q = p; int indent = 0;
            while (*q == ' ' || *q == '\t') { indent += (*q == '\t') ? 4 : 1; ++q; }
            if (*q == '\n') { ++line; p = q + 1; continue; }
            if (*q == '#') { while (*q && *q != '\n') ++q; if (*q == '\n') { ++line; ++q; } p = q; continue; }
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
            if (c == '0' && (p[1] == 'x' || p[1] == 'X')) {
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

constexpr int MAX_STRUCTS = 64;
struct StructType { const char* name; int nameLen; const char* fname[32]; int flen[32]; int nfields; };
StructType g_structs[MAX_STRUCTS]; int g_nstructs = 0;

struct Local { const char* name; int len; };
Local g_locals[MAX_LOCALS]; int g_nlocals = 0;
Fn*   g_cf = nullptr;
Buf   g_main = { nullptr, 0, 0 };
int   g_mainLocals = 0;
Buf*  g_code = nullptr;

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

int builtinId(const char* n, int len) {
    static const char* names[] = {
        "print","len","str","int","float","range","append","abs","input","bool","chr","ord",
        "alloc","free","peek8","peek16","peek32","poke8","poke16","poke32",
        "open","read","write","close","read_file","write_file",
        "ticks","uptime","sleep",
        "window","gfx_clear","gfx_rect","gfx_pixel","gfx_line","gfx_text","gfx_flush","poll_event",
        "syscall","hex","rgb",
        "split","join","find","replace","upper","lower","strip","startswith","endswith","substr",
        "pop","insert","sort","dict","keys","has","remove","contains",
        "thread_spawn","thread_alive","thread_count",
    };
    for (int i = 0; i < (int)(sizeof(names)/sizeof(names[0])); ++i) if (nameEq(n, len, names[i], slen(names[i]))) return i;
    return -1;
}

Token& peek() { return g_toks[g_cur]; }
bool   check(u8 t) { return peek().type == t; }
Token& advance() { Token& t = g_toks[g_cur]; if (g_cur < g_ntoks - 1) ++g_cur; return t; }
bool   match(u8 t) { if (check(t)) { advance(); return true; } return false; }
void   consume(u8 t, const char* msg) { if (check(t)) advance(); else errorAt(peek().line, msg); }
void   skipNewlines() { while (check(T_NEWLINE)) advance(); }

void parseExpr();

void parseCall(int fi, int bid) {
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
        case T_LB: {
            int n = 0;
            if (!check(T_RB)) { do { parseExpr(); ++n; } while (match(T_COMMA)); }
            consume(T_RB, "expected ']'");
            emitOp(OP_LIST); emitU16(n);
        } break;
        case T_NAME: {
            if (check(T_LP)) {
                advance();
                int bid = builtinId(t.start, t.len);
                int st = bid < 0 ? resolveStruct(t.start, t.len) : -1;
                if (st >= 0) {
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
            } else {
                int sl = resolveLocal(t.start, t.len);
                if (sl < 0) { errorAt(t.line, "unknown name"); return; }
                emitOp(OP_GET); emitByte((u8)sl);
            }
        } break;
        default: errorAt(t.line, "expected expression"); break;
    }
}

void parsePostfix() {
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

void parseBlock();
void parseStatement();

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

void compileAssignChain() {
    Token base = advance();
    if (base.type != T_NAME) { errorAt(base.line, "invalid assignment target"); return; }
    if (check(T_ASSIGN)) {
        advance(); parseExpr();
        int sl = ensureLocal(base.start, base.len);
        emitOp(OP_STORE); emitByte((u8)sl);
        return;
    }
    int sl = resolveLocal(base.start, base.len);
    if (sl < 0) { errorAt(base.line, "unknown name"); return; }
    emitOp(OP_GET); emitByte((u8)sl);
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
    for (int i = 0; i < L.ncont; ++i) patchJumpTo(L.contPatch[i], (int)g_code->len);
    emitLoopTo(start);
    endLoopBreaks();
    patchJump(exitJ);
}

void parseFor() {
    Token var = peek(); consume(T_NAME, "expected loop variable");
    consume(T_IN, "expected 'in'");
    int slIter = addLocal("$iter", 5);
    int slIdx  = addLocal("$idx", 4);
    int slVar  = ensureLocal(var.start, var.len);
    parseExpr(); emitOp(OP_STORE); emitByte((u8)slIter);
    emitConst(vInt(0)); emitOp(OP_STORE); emitByte((u8)slIdx);
    consume(T_COLON, "expected ':'");
    int start = (int)g_code->len;
    emitOp(OP_GET); emitByte((u8)slIdx);
    emitOp(OP_GET); emitByte((u8)slIter); emitOp(OP_LEN);
    emitOp(OP_LT);
    int exitJ = emitJump(OP_JMP_FALSE);
    emitOp(OP_GET); emitByte((u8)slIter);
    emitOp(OP_GET); emitByte((u8)slIdx); emitOp(OP_INDEX_GET);
    emitOp(OP_STORE); emitByte((u8)slVar);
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

void skipDecl() {
    advance();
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

void registerStructs() {
    int depth = 0;
    for (int i = 0; i < g_ntoks && g_toks[i].type != T_EOF; ++i) {
        if (g_toks[i].type == T_INDENT) { ++depth; continue; }
        if (g_toks[i].type == T_DEDENT) { --depth; continue; }
        if (depth == 0 && g_toks[i].type == T_STRUCT && g_toks[i+1].type == T_NAME) {
            if (g_nstructs >= MAX_STRUCTS) { errorAt(g_toks[i].line, "too many structs"); return; }
            StructType& s = g_structs[g_nstructs];
            s.name = g_toks[i+1].start; s.nameLen = g_toks[i+1].len; s.nfields = 0;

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
// Словарь - это список пар ключ, значение подряд с typeId DICT_TYPE. Ключи сравниваются
// как ==, поиск линейный: словари в скриптах маленькие.
constexpr int DICT_TYPE = -2;
bool isDict(const Value& v) { return v.t == V_LIST && v.l && v.l->typeId == DICT_TYPE; }
bool valEq(const Value& a, const Value& b);
int dictFind(List* d, const Value& k) {
    for (int i = 0; i + 1 < d->len; i += 2) if (valEq(d->items[i], k)) return i;
    return -1;
}
void dictToStr(List* L, char* out, int cap) {
    int o = 0; out[o++] = '{';
    for (int i = 0; i + 1 < L->len && o < cap - 2; i += 2) {
        if (i) { out[o++] = ','; out[o++] = ' '; }
        char tmp[64]; valToStr(L->items[i], tmp, sizeof(tmp));
        for (int k = 0; tmp[k] && o < cap - 4; ++k) out[o++] = tmp[k];
        out[o++] = ':'; out[o++] = ' ';
        valToStr(L->items[i + 1], tmp, sizeof(tmp));
        for (int k = 0; tmp[k] && o < cap - 2; ++k) out[o++] = tmp[k];
    }
    out[o++] = '}'; out[o] = 0;
}

void valToStr(const Value& v, char* out, int cap) {
    if (isDict(v)) { dictToStr(v.l, out, cap); return; }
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

struct Frame { Fn* fn; u32 ip; int base; };
// Потоки YScript зелёные: у каждого свой стек значений и вызовов, а переключает их
// runStep по очереди, отдавая каждому часть бюджета. Поток 0 - сама программа.
Value g_mainStack[STACK_MAX];
Frame g_mainFrames[FRAMES_MAX];
Value* g_stack = g_mainStack; int g_sp = 0;
Frame* g_frames = g_mainFrames; int g_fp = 0;
struct Thread {
    bool used = false;
    Value* stack = nullptr; Frame* frames = nullptr;
    int sp = 0, fp = 0, status = YS_IDLE;
    u64 wake = 0;
};
Thread g_th[MAX_THREADS];
int g_curTh = 0;

int  g_status = YS_IDLE;
int  g_suspend = 0;
u64  g_nextFrame = 0;
u64  g_wakeTick = 0;
int  g_budget = 0;
bool g_yielded = false;
bool g_inputReady = false;
char g_inputBuf[256];
char* g_srcCopy = nullptr;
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

// --- строки и списки для встроенных функций ---
const char* strOf(const Value& v) { return v.t == V_STR && v.s ? v.s : ""; }
Value strVal(const char* s, int n) { return vStr(dupStr(s, n)); }
int strFind(const char* s, const char* sub) {
    int n = slen(s), m = slen(sub);
    if (!m) return 0;
    for (int i = 0; i + m <= n; ++i) { int k = 0; while (k < m && s[i + k] == sub[k]) ++k; if (k == m) return i; }
    return -1;
}
bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
// Регистр: латиница и кириллица в UTF-8 (а-п D0 B0-BF, р-я D1 80-8F, ё D1 91).
Value caseConv(const char* s, bool up) {
    int n = slen(s);
    char* r = static_cast<char*>(heap::kmalloc(n + 1));
    if (!r) return vStr("");
    for (int i = 0; i < n; ++i) r[i] = s[i];
    r[n] = 0; track(r);
    for (int i = 0; i < n; ++i) {
        u8 a = (u8)r[i], b = i + 1 < n ? (u8)r[i + 1] : 0;
        if (up) {
            if (a >= 'a' && a <= 'z') r[i] = (char)(a - 32);
            else if (a == 0xD0 && b >= 0xB0 && b <= 0xBF) { r[i + 1] = (char)(b - 0x20); ++i; }
            else if (a == 0xD1 && b >= 0x80 && b <= 0x8F) { r[i] = (char)0xD0; r[i + 1] = (char)(b + 0x20); ++i; }
            else if (a == 0xD1 && b == 0x91) { r[i] = (char)0xD0; r[i + 1] = (char)0x81; ++i; }
        } else {
            if (a >= 'A' && a <= 'Z') r[i] = (char)(a + 32);
            else if (a == 0xD0 && b >= 0x90 && b <= 0x9F) { r[i + 1] = (char)(b + 0x20); ++i; }
            else if (a == 0xD0 && b >= 0xA0 && b <= 0xAF) { r[i] = (char)0xD1; r[i + 1] = (char)(b - 0x20); ++i; }
            else if (a == 0xD0 && b == 0x81) { r[i] = (char)0xD1; r[i + 1] = (char)0x91; ++i; }
        }
    }
    return vStr(r);
}
// Порядок для sort: числа по значению, строки побайтно (для кириллицы это алфавит, кроме ё).
bool valLess(const Value& a, const Value& b) {
    if (isNum(a) && isNum(b)) return (a.t == V_FLT || b.t == V_FLT) ? toFP(a) < toFP(b) : a.i < b.i;
    if (a.t == V_STR && b.t == V_STR) { const char* x = strOf(a); const char* y = strOf(b); int i = 0; while (x[i] && x[i] == y[i]) ++i; return (u8)x[i] < (u8)y[i]; }
    return a.t < b.t;
}

bool doTextBuiltin(int id, int argc) {
    Value a0 = argc > 0 ? g_stack[g_sp - argc] : vNone();
    Value a1 = argc > 1 ? g_stack[g_sp - argc + 1] : vNone();
    Value a2 = argc > 2 ? g_stack[g_sp - argc + 2] : vNone();
    Value r = vNone();
    switch (id) {
        case 40: {   // split(s[, sep]): без разделителя режет по пробелам и выкидывает пустые
            const char* s = strOf(a0); const char* sep = strOf(a1);
            List* L = newList(8); int n = slen(s), m = slen(sep);
            if (!m) {
                for (int i = 0; i < n;) { while (i < n && isSpace(s[i])) ++i; int st = i; while (i < n && !isSpace(s[i])) ++i; if (i > st) listPush(L, strVal(s + st, i - st)); }
            } else {
                int st = 0;
                for (int i = 0; i + m <= n;) { int k = 0; while (k < m && s[i + k] == sep[k]) ++k; if (k == m) { listPush(L, strVal(s + st, i - st)); i += m; st = i; } else ++i; }
                listPush(L, strVal(s + st, n - st));
            }
            r = vList(L);
        } break;
        case 41: {   // join(sep, list)
            if (a1.t != V_LIST || !a1.l) return rt("join() needs a list");
            const char* sep = strOf(a0); int ms = slen(sep), total = 0;
            char tmp[256];
            for (int i = 0; i < a1.l->len; ++i) { valToStr(a1.l->items[i], tmp, sizeof tmp); total += slen(tmp) + ms; }
            char* out = static_cast<char*>(heap::kmalloc(total + 1));
            if (!out) return rt("out of memory");
            int o = 0;
            for (int i = 0; i < a1.l->len; ++i) {
                if (i) for (int k = 0; k < ms; ++k) out[o++] = sep[k];
                valToStr(a1.l->items[i], tmp, sizeof tmp);
                for (int k = 0; tmp[k]; ++k) out[o++] = tmp[k];
            }
            out[o] = 0; track(out); r = vStr(out);
        } break;
        case 42: r = vInt(strFind(strOf(a0), strOf(a1))); break;
        case 43: {   // replace(s, old, new)
            const char* s = strOf(a0); const char* from = strOf(a1); const char* to = strOf(a2);
            int n = slen(s), m = slen(from), t = slen(to);
            if (!m) { r = a0; break; }
            int cnt = 0; for (int i = 0; i + m <= n;) { if (strFind(s + i, from) == 0) { ++cnt; i += m; } else ++i; }
            char* out = static_cast<char*>(heap::kmalloc(n + cnt * (t > m ? t - m : 0) + 1));
            if (!out) return rt("out of memory");
            int o = 0;
            for (int i = 0; i < n;) {
                int k = 0; while (k < m && i + k < n && s[i + k] == from[k]) ++k;
                if (k == m) { for (int j = 0; j < t; ++j) out[o++] = to[j]; i += m; }
                else out[o++] = s[i++];
            }
            out[o] = 0; track(out); r = vStr(out);
        } break;
        case 44: r = caseConv(strOf(a0), true); break;
        case 45: r = caseConv(strOf(a0), false); break;
        case 46: {
            const char* s = strOf(a0); int b = 0, e = slen(s);
            while (b < e && isSpace(s[b])) ++b;
            while (e > b && isSpace(s[e - 1])) --e;
            r = strVal(s + b, e - b);
        } break;
        case 47: { const char* s = strOf(a0); const char* p = strOf(a1); int m = slen(p), k = 0; while (k < m && s[k] == p[k]) ++k; r = vBool(k == m); } break;
        case 48: { const char* s = strOf(a0); const char* p = strOf(a1); int n = slen(s), m = slen(p); bool ok = m <= n; for (int k = 0; ok && k < m; ++k) ok = s[n - m + k] == p[k]; r = vBool(ok); } break;
        case 49: {   // substr(s, start[, len]) в байтах, как len() и s[i]
            const char* s = strOf(a0); int n = slen(s);
            int st = (int)a1.i; if (st < 0) st = 0; if (st > n) st = n;
            int ln = argc > 2 ? (int)a2.i : n - st; if (ln < 0) ln = 0; if (st + ln > n) ln = n - st;
            r = strVal(s + st, ln);
        } break;
        case 50: {   // pop(list[, i])
            if (a0.t != V_LIST || !a0.l || isDict(a0)) return rt("pop() needs a list");
            List* L = a0.l; if (!L->len) return rt("pop() from empty list");
            int i = argc > 1 ? (int)a1.i : L->len - 1;
            if (i < 0 || i >= L->len) return rt("list index out of range");
            r = L->items[i];
            for (int k = i + 1; k < L->len; ++k) L->items[k - 1] = L->items[k];
            --L->len;
        } break;
        case 51: {   // insert(list, i, v)
            if (a0.t != V_LIST || !a0.l || isDict(a0)) return rt("insert() needs a list");
            List* L = a0.l; int i = (int)a1.i; if (i < 0) i = 0; if (i > L->len) i = L->len;
            listPush(L, a2);
            for (int k = L->len - 1; k > i; --k) L->items[k] = L->items[k - 1];
            L->items[i] = a2;
        } break;
        case 52: {   // sort(list) на месте, вставками: стабильно и хватает для скриптов
            if (a0.t != V_LIST || !a0.l || isDict(a0)) return rt("sort() needs a list");
            List* L = a0.l;
            for (int i = 1; i < L->len; ++i) { Value x = L->items[i]; int j = i - 1; while (j >= 0 && valLess(x, L->items[j])) { L->items[j + 1] = L->items[j]; --j; } L->items[j + 1] = x; }
        } break;
        case 53: { List* L = newList(8); if (L) L->typeId = DICT_TYPE; r = vList(L); } break;
        case 54: {
            if (!isDict(a0)) return rt("keys() needs a dict");
            List* K = newList(a0.l->len / 2 + 1);
            for (int i = 0; i + 1 < a0.l->len; i += 2) listPush(K, a0.l->items[i]);
            r = vList(K);
        } break;
        case 55: { if (!isDict(a0)) return rt("has() needs a dict"); r = vBool(dictFind(a0.l, a1) >= 0); } break;
        case 56: {   // remove(dict, key) или remove(list, index)
            if (isDict(a0)) {
                int k = dictFind(a0.l, a1);
                if (k >= 0) { for (int i = k + 2; i < a0.l->len; ++i) a0.l->items[i - 2] = a0.l->items[i]; a0.l->len -= 2; }
            } else if (a0.t == V_LIST && a0.l) {
                int i = (int)a1.i; if (i < 0 || i >= a0.l->len) return rt("list index out of range");
                for (int k = i + 1; k < a0.l->len; ++k) a0.l->items[k - 1] = a0.l->items[k];
                --a0.l->len;
            } else return rt("remove() needs a list or dict");
        } break;
        case 57: {   // contains(строка или список, что ищем)
            if (a0.t == V_STR) r = vBool(strFind(strOf(a0), strOf(a1)) >= 0);
            else if (isDict(a0)) r = vBool(dictFind(a0.l, a1) >= 0);
            else if (a0.t == V_LIST && a0.l) { bool f = false; for (int i = 0; i < a0.l->len && !f; ++i) f = valEq(a0.l->items[i], a1); r = vBool(f); }
            else r = vBool(false);
        } break;
        default: return rt("unknown builtin");
    }
    g_sp -= argc;
    push(r);
    return true;
}

bool threadBuiltin(int id, int argc);

bool doBuiltin(int id, int argc) {
    if (id >= 58) return threadBuiltin(id, argc);
    if (id >= 40) return doTextBuiltin(id, argc);
    Value a0 = argc > 0 ? g_stack[g_sp - argc] : vNone();
    switch (id) {
        case 0: {
            char line[512]; int o = 0;
            for (int i = 0; i < argc; ++i) { if (i && o < 510) line[o++] = ' ';
                char tmp[256]; valToStr(g_stack[g_sp - argc + i], tmp, sizeof(tmp));
                for (int k = 0; tmp[k] && o < 510; ++k) line[o++] = tmp[k]; }
            line[o] = 0; g_sp -= argc; emit_(line); emit_("\n"); push(vNone());
        } break;
        case 1: {
            if (argc != 1) return rt("len() takes 1 argument");
            i64 n = a0.t == V_STR ? slen(a0.s ? a0.s : "") : isDict(a0) ? a0.l->len / 2 : a0.t == V_LIST ? (a0.l ? a0.l->len : 0) : 0;
            g_sp -= argc; push(vInt(n));
        } break;
        case 2: { char tmp[256]; valToStr(a0, tmp, sizeof(tmp)); g_sp -= argc; push(vStr(dupStr(tmp, slen(tmp)))); } break;
        case 3: {
            i64 r = 0;
            if (a0.t == V_FLT) r = a0.i >> FP; else if (a0.t == V_INT || a0.t == V_BOOL) r = a0.i;
            else if (a0.t == V_STR) { const char* s = a0.s ? a0.s : ""; bool neg = *s=='-'; if (neg||*s=='+') ++s; while (*s>='0'&&*s<='9') { r = r*10 + (*s-'0'); ++s; } if (neg) r=-r; }
            g_sp -= argc; push(vInt(r));
        } break;
        case 4: {
            i64 r = 0;
            if (a0.t == V_FLT) r = a0.i; else if (a0.t == V_INT || a0.t == V_BOOL) r = a0.i << FP;
            g_sp -= argc; push(vFlt(r));
        } break;
        case 5: {
            i64 lo = 0, hi = 0, step = 1;
            if (argc == 1) hi = a0.i; else if (argc >= 2) { lo = g_stack[g_sp-argc].i; hi = g_stack[g_sp-argc+1].i; if (argc >= 3) step = g_stack[g_sp-argc+2].i; }
            if (step == 0) return rt("range() step must not be zero");
            List* L = newList(8); int guard = 0;
            if (step > 0) for (i64 x = lo; x < hi; x += step) { if (++guard > RANGE_CAP) return rt("range() too large"); listPush(L, vInt(x)); }
            else for (i64 x = lo; x > hi; x += step) { if (++guard > RANGE_CAP) return rt("range() too large"); listPush(L, vInt(x)); }
            g_sp -= argc; push(vList(L));
        } break;
        case 6: {
            if (argc != 2) return rt("append() takes 2 arguments");
            Value lst = g_stack[g_sp-argc]; Value x = g_stack[g_sp-argc+1];
            if (lst.t != V_LIST) return rt("append() needs a list");
            listPush(lst.l, x); g_sp -= argc; push(vNone());
        } break;
        case 7: { i64 r; if (a0.t==V_FLT) r = a0.i<0?-a0.i:a0.i; else r = a0.i<0?-a0.i:a0.i; g_sp -= argc; push(a0.t==V_FLT?vFlt(r):vInt(r)); } break;
        case 8: {
            if (argc >= 1 && a0.t == V_STR) emit_(a0.s);
            g_sp -= argc; g_suspend = 2;
        } break;
        case 9: { bool b = truthy(a0); g_sp -= argc; push(vBool(b)); } break;
        case 10: { char* s = static_cast<char*>(heap::kmalloc(2)); s[0]=(char)(a0.i & 0x7F); s[1]=0; track(s); g_sp -= argc; push(vStr(s)); } break;
        case 11: { i64 r = (a0.t==V_STR && a0.s) ? (u8)a0.s[0] : 0; g_sp -= argc; push(vInt(r)); } break;

        case 12: { u64 addr = host::memAlloc((u64)a0.i); g_sp -= argc; push(vInt((i64)addr)); } break;
        case 13: { host::memFree((u64)a0.i); g_sp -= argc; push(vNone()); } break;
        case 14: case 15: case 16: {
            int w = id==14?1:id==15?2:4; if (!host::memValid((u64)a0.i, w)) return rt("invalid memory read");
            i64 r = (i64)host::memPeek((u64)a0.i, w); g_sp -= argc; push(vInt(r));
        } break;
        case 17: case 18: case 19: {
            int w = id==17?1:id==18?2:4; Value val = g_stack[g_sp-argc+1];
            if (!host::memValid((u64)a0.i, w)) return rt("invalid memory write");
            host::memPoke((u64)a0.i, w, (u64)val.i); g_sp -= argc; push(vNone());
        } break;
        case 20: {
            const char* path = a0.t==V_STR?a0.s:""; const char* m = (argc>1 && g_stack[g_sp-argc+1].t==V_STR)?g_stack[g_sp-argc+1].s:"r";
            int mode = m[0]=='w'?1:m[0]=='a'?2:0; int h = host::fileOpen(path, mode); g_sp -= argc; push(vInt(h));
        } break;
        case 21: {
            char* buf = static_cast<char*>(heap::kmalloc(65536)); int n = buf?host::fileRead((int)a0.i, buf, 65536):0;
            Value r = vStr(dupStr(buf?buf:"", n>0?n:0)); if (buf) heap::kfree(buf); g_sp -= argc; push(r);
        } break;
        case 22: {
            Value d = argc>1?g_stack[g_sp-argc+1]:vStr(""); const char* s = d.t==V_STR?d.s:""; int ln = slen(s);
            bool ok = host::fileWrite((int)a0.i, s, ln); g_sp -= argc; push(vBool(ok));
        } break;
        case 23: { host::fileClose((int)a0.i); g_sp -= argc; push(vNone()); } break;
        case 24: {
            const char* path = a0.t==V_STR?a0.s:""; int h = host::fileOpen(path, 0);
            char* buf = static_cast<char*>(heap::kmalloc(65536)); int n = (h>=0 && buf)?host::fileRead(h, buf, 65536):0;
            if (h>=0) host::fileClose(h); Value r = vStr(dupStr(buf?buf:"", n>0?n:0)); if (buf) heap::kfree(buf);
            g_sp -= argc; push(r);
        } break;
        case 25: {
            const char* path = a0.t==V_STR?a0.s:""; Value d = argc>1?g_stack[g_sp-argc+1]:vStr(""); const char* s = d.t==V_STR?d.s:""; int ln = slen(s);
            int h = host::fileOpen(path, 1); bool ok = false; if (h>=0) { ok = host::fileWrite(h, s, ln); host::fileClose(h); }
            g_sp -= argc; push(vBool(ok));
        } break;
        case 26: { g_sp -= argc; push(vInt((i64)host::ticks())); } break;
        case 27: { g_sp -= argc; push(vInt((i64)(host::ticks()/host::hz()))); } break;
        case 28: {
            g_wakeTick = host::ticks() + ((u64)a0.i * host::hz()) / 1000;
            g_sp -= argc; g_suspend = 1;
        } break;
        case 29: {
            const char* t = a0.t==V_STR?a0.s:"Ыскрипт"; int w = argc>1?(int)g_stack[g_sp-argc+1].i:640; int h = argc>2?(int)g_stack[g_sp-argc+2].i:400;
            host::winOpen(t, w, h); g_sp -= argc; push(vNone());
        } break;
        case 30: { host::winClear((u32)a0.i); g_sp -= argc; push(vNone()); } break;
        case 31: {
            int x=(int)a0.i, y=argc>1?(int)g_stack[g_sp-argc+1].i:0, w=argc>2?(int)g_stack[g_sp-argc+2].i:0, h=argc>3?(int)g_stack[g_sp-argc+3].i:0; u32 c=argc>4?(u32)g_stack[g_sp-argc+4].i:0xFFFFFF;
            host::winRect(x,y,w,h,c); g_sp -= argc; push(vNone());
        } break;
        case 32: {
            int x=(int)a0.i, y=argc>1?(int)g_stack[g_sp-argc+1].i:0; u32 c=argc>2?(u32)g_stack[g_sp-argc+2].i:0xFFFFFF;
            host::winPixel(x,y,c); g_sp -= argc; push(vNone());
        } break;
        case 33: {
            int x0=(int)a0.i,y0=argc>1?(int)g_stack[g_sp-argc+1].i:0,x1=argc>2?(int)g_stack[g_sp-argc+2].i:0,y1=argc>3?(int)g_stack[g_sp-argc+3].i:0; u32 c=argc>4?(u32)g_stack[g_sp-argc+4].i:0xFFFFFF;
            host::winLine(x0,y0,x1,y1,c); g_sp -= argc; push(vNone());
        } break;
        case 34: {
            int x=(int)a0.i, y=argc>1?(int)g_stack[g_sp-argc+1].i:0; const char* s=argc>2&&g_stack[g_sp-argc+2].t==V_STR?g_stack[g_sp-argc+2].s:""; u32 c=argc>3?(u32)g_stack[g_sp-argc+3].i:0xFFFFFF;
            host::winText(x,y,s,c); g_sp -= argc; push(vNone());
        } break;
        case 35: {
            host::winFlush(); g_sp -= argc;
            u64 now = host::ticks(), per = (host::hz() + 30) / 60;
            if (!per) per = 1;
            if (g_nextFrame + per < now) g_nextFrame = now;
            if (now < g_nextFrame) { g_wakeTick = g_nextFrame; g_suspend = 1; }
            else push(vNone());
            g_nextFrame += per;
        } break;
        case 36: { Ev e; bool ev = evPop(e); g_sp -= argc;
                   if (!ev) push(vNone()); else { List* L=newList(3); listPush(L,vInt(e.type)); listPush(L,vInt(e.a)); listPush(L,vInt(e.b)); push(vList(L)); } } break;
        case 37: {
            i64 n=a0.i, a=argc>1?g_stack[g_sp-argc+1].i:0, b=argc>2?g_stack[g_sp-argc+2].i:0, cc=argc>3?g_stack[g_sp-argc+3].i:0, dd=argc>4?g_stack[g_sp-argc+4].i:0;
            i64 r = host::rawSyscall(n,a,b,cc,dd); g_sp -= argc; push(vInt(r));
        } break;
        case 38: {
            char b[24]; b[0]='0'; b[1]='x'; u64 v=(u64)a0.i; int o=2; char t[20]; int tn=0; if(!v) t[tn++]='0'; while(v){ int d=v&0xF; t[tn++]=(char)(d<10?'0'+d:'a'+d-10); v>>=4; } while(tn) b[o++]=t[--tn]; b[o]=0;
            g_sp -= argc; push(vStr(dupStr(b, o)));
        } break;
        case 39: {
            i64 r=a0.i&0xFF, g=argc>1?g_stack[g_sp-argc+1].i&0xFF:0, bl=argc>2?g_stack[g_sp-argc+2].i&0xFF:0;
            g_sp -= argc; push(vInt((r<<16)|(g<<8)|bl));
        } break;
        default: return rt("unknown builtin");
    }
    return true;
}

Fn g_mainFn;

// Новый поток: функция по имени и её аргументы. Списки и словари передаются ссылкой,
// через них потоки и обмениваются данными.
int spawnThread(const char* name, const Value* args, int argc) {
    int fi = -1;
    for (int i = 0; i < g_nfns; ++i) if (nameEq(g_fns[i].name, g_fns[i].nameLen, name, slen(name))) fi = i;
    if (fi < 0) { rt("thread_spawn: no such function"); return -2; }
    Fn* fn = &g_fns[fi];
    if (fn->arity != argc) { rt("thread_spawn: wrong number of arguments"); return -2; }
    for (int t = 1; t < MAX_THREADS; ++t) {
        Thread& th = g_th[t];
        if (th.used && th.status != YS_DONE) continue;
        if (!th.stack) th.stack = static_cast<Value*>(heap::kmalloc(sizeof(Value) * STACK_MAX));
        if (!th.frames) th.frames = static_cast<Frame*>(heap::kmalloc(sizeof(Frame) * FRAMES_MAX));
        if (!th.stack || !th.frames) return -1;
        th.used = true;
        th.sp = 0;
        for (int k = 0; k < argc; ++k) th.stack[th.sp++] = args[k];
        for (int k = argc; k < fn->nLocals && th.sp < STACK_MAX; ++k) th.stack[th.sp++] = vNone();
        th.frames[0] = { fn, 0, 0 };
        th.fp = 1;
        th.status = YS_RUNNING;
        th.wake = 0;
        return t;
    }
    return -1;
}

bool threadBuiltin(int id, int argc) {
    Value a0 = argc > 0 ? g_stack[g_sp - argc] : vNone();
    Value r = vNone();
    if (id == 58) {
        if (a0.t != V_STR) return rt("thread_spawn(\"function\", args...)");
        int t = spawnThread(a0.s, g_stack + g_sp - argc + 1, argc - 1);
        if (t == -2) return false;
        r = vInt(t);
    } else if (id == 59) {
        int t = (int)a0.i;
        r = vBool(t > 0 && t < MAX_THREADS && g_th[t].used && g_th[t].status != YS_DONE);
    } else if (id == 60) {
        int n = 0;
        for (int t = 1; t < MAX_THREADS; ++t) if (g_th[t].used && g_th[t].status != YS_DONE) ++n;
        r = vInt(n);
    } else return rt("unknown builtin");
    g_sp -= argc;
    push(r);
    return true;
}

void saveThread(int t) {
    Thread& th = g_th[t];
    th.sp = g_sp; th.fp = g_fp; th.wake = g_wakeTick;
}
void loadThread(int t) {
    Thread& th = g_th[t];
    g_curTh = t;
    g_stack = th.stack; g_frames = th.frames; g_sp = th.sp; g_fp = th.fp; g_wakeTick = th.wake;
}
void freeThreads() {
    for (int t = 1; t < MAX_THREADS; ++t) {
        if (g_th[t].stack) heap::kfree(g_th[t].stack);
        if (g_th[t].frames) heap::kfree(g_th[t].frames);
        g_th[t] = Thread();
    }
    g_th[0] = Thread();
    g_curTh = 0;
    g_stack = g_mainStack; g_frames = g_mainFrames;
}

void execSetup() {
    g_sp = 0; g_fp = 0; g_rterr = false;
    g_suspend = 0; g_yielded = false; g_inputReady = false; g_evh = g_evt = 0;
    g_mainFn.name = "main"; g_mainFn.nameLen = 4; g_mainFn.arity = 0;
    g_mainFn.nLocals = g_mainLocals; g_mainFn.startTok = 0; g_mainFn.code = g_main;
    g_frames[g_fp++] = { &g_mainFn, 0, 0 };
    for (int i = 0; i < g_mainFn.nLocals; ++i) push(vNone());
    g_th[0].used = true; g_th[0].stack = g_mainStack; g_th[0].frames = g_mainFrames;
    g_th[0].status = YS_RUNNING;
    saveThread(0);
}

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
            case OP_LEN: { Value v = pop(); i64 n = v.t==V_STR?slen(v.s?v.s:""):isDict(v)?v.l->len/2:v.t==V_LIST?(v.l?v.l->len:0):0; push(vInt(n)); } break;
            case OP_INDEX_GET: {
                Value idx = pop(), c = pop();
                if (isDict(c)) { int k = dictFind(c.l, idx); if (k < 0) return rt("key not found"); push(c.l->items[k + 1]); }
                else if (c.t == V_LIST) { if (!c.l || idx.i < 0 || idx.i >= c.l->len) return rt("list index out of range"); push(c.l->items[idx.i]); }
                else if (c.t == V_STR) { int n = slen(c.s?c.s:""); if (idx.i < 0 || idx.i >= n) return rt("string index out of range"); char* ch = static_cast<char*>(heap::kmalloc(2)); ch[0]=c.s[idx.i]; ch[1]=0; track(ch); push(vStr(ch)); }
                else return rt("value is not indexable");
            } break;
            case OP_INDEX_SET: {
                Value val = pop(), idx = pop(), c = pop();
                if (isDict(c)) { int k = dictFind(c.l, idx); if (k >= 0) c.l->items[k + 1] = val; else { listPush(c.l, idx); listPush(c.l, val); } break; }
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
                for (int i = argc; i < fn->nLocals; ++i) push(vNone());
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

int stepVM(int budget) {
    g_budget = budget; g_yielded = false;
    bool done = execLoop();
    if (g_yielded) return g_status;
    return done ? YS_DONE : YS_ERROR;
}

constexpr int STEP_BUDGET = 200000;

void finishRun() { host::scriptEnd(); freeAll(); freeThreads(); if (g_srcCopy) { heap::kfree(g_srcCopy); g_srcCopy = nullptr; } g_status = YS_IDLE; }
}

namespace {
// --- Модули ---
// Строка "import имя" в начале строки подтягивает файл имя.ys из папки программы (или
// по пути, если он указан). Текст модуля дописывается в конец программы: так номера
// строк в ошибках основного файла не съезжают, а функции видны отовсюду, потому что
// компилятор сначала собирает имена всех функций. Сама строка import становится пустой.
char g_baseDir[192] = "/";
constexpr int MAX_MODULES = 16, MODULE_MAX = 256 * 1024;

struct ModSet { char names[MAX_MODULES][64]; int n = 0; };

bool readModule(const char* name, int nameLen, char* out, int cap, int& len) {
    char path[320];
    for (int attempt = 0; attempt < 4; ++attempt) {
        int k = 0;
        bool abs = name[0] == '/';
        if (!abs && attempt < 2) { for (int i = 0; g_baseDir[i] && k < 200; ++i) path[k++] = g_baseDir[i]; if (k && path[k - 1] != '/') path[k++] = '/'; }
        for (int i = 0; i < nameLen && k < 300; ++i) path[k++] = name[i];
        if (attempt % 2 == 0) { const char* e = ".ys"; for (int i = 0; e[i]; ++i) path[k++] = e[i]; }
        path[k] = 0;
        int h = host::fileOpen(path, 0);
        if (h < 0) continue;
        len = host::fileRead(h, out, cap);
        host::fileClose(h);
        if (len >= 0) return true;
    }
    return false;
}

bool appendText(char*& buf, int& len, int& cap, const char* s, int n) {
    if (len + n + 1 > cap) {
        int nc = (len + n + 1) * 2;
        char* nb = static_cast<char*>(heap::kmalloc(nc));
        if (!nb) return false;
        for (int i = 0; i < len; ++i) nb[i] = buf[i];
        if (buf) heap::kfree(buf);
        buf = nb; cap = nc;
    }
    for (int i = 0; i < n; ++i) buf[len++] = s[i];
    buf[len] = 0;
    return true;
}

// Текст без строк import и список того, что импортировать.
bool expandOne(const char* src, char*& out, int& len, int& cap, ModSet& seen, int depth, char* tmp) {
    if (depth > 4) { emit_("import: too deep\n"); return false; }
    const char* p = src;
    // Сначала сам файл, импорты запоминаем.
    char want[MAX_MODULES][64]; int nWant = 0;
    while (*p) {
        const char* e = p; while (*e && *e != '\n') ++e;
        bool imp = e - p > 7 && p[0] == 'i' && p[1] == 'm' && p[2] == 'p' && p[3] == 'o' && p[4] == 'r' && p[5] == 't' && p[6] == ' ';
        if (imp) {
            const char* nm = p + 7; while (nm < e && *nm == ' ') ++nm;
            const char* ne = e; while (ne > nm && (ne[-1] == ' ' || ne[-1] == '\r')) --ne;
            if (ne > nm && nWant < MAX_MODULES && ne - nm < 63) {
                for (int i = 0; i < ne - nm; ++i) want[nWant][i] = nm[i];
                want[nWant][ne - nm] = 0; ++nWant;
            }
        } else if (!appendText(out, len, cap, p, (int)(e - p))) return false;
        if (!appendText(out, len, cap, "\n", 1)) return false;
        p = *e ? e + 1 : e;
    }
    for (int w = 0; w < nWant; ++w) {
        bool dup = false;
        for (int i = 0; i < seen.n; ++i) { int k = 0; while (want[w][k] && want[w][k] == seen.names[i][k]) ++k; if (!want[w][k] && !seen.names[i][k]) dup = true; }
        if (dup) continue;
        if (seen.n >= MAX_MODULES) { emit_("import: too many modules\n"); return false; }
        int k = 0; for (; want[w][k]; ++k) seen.names[seen.n][k] = want[w][k]; seen.names[seen.n][k] = 0; ++seen.n;
        int mlen = 0;
        if (!readModule(want[w], k, tmp, MODULE_MAX, mlen)) { emit_("import: module not found: "); emit_(want[w]); emit_("\n"); return false; }
        char* copy = static_cast<char*>(heap::kmalloc(mlen + 1));
        if (!copy) return false;
        for (int i = 0; i <= mlen; ++i) copy[i] = tmp[i];
        bool ok = expandOne(copy, out, len, cap, seen, depth + 1, tmp);
        heap::kfree(copy);
        if (!ok) return false;
    }
    return true;
}

// Программа целиком с модулями, в куче. nullptr - ошибка (уже выведена).
char* expandImports(const char* src) {
    char* out = nullptr; int len = 0, cap = 0;
    char* tmp = static_cast<char*>(heap::kmalloc(MODULE_MAX));
    if (!tmp) return nullptr;
    ModSet seen;
    bool ok = appendText(out, len, cap, "", 0) && expandOne(src, out, len, cap, seen, 0, tmp);
    heap::kfree(tmp);
    if (!ok) { if (out) heap::kfree(out); return nullptr; }
    return out;
}
}

void setBaseDir(const char* dir) {
    int i = 0;
    for (; dir && dir[i] && i < (int)sizeof(g_baseDir) - 1; ++i) g_baseDir[i] = dir[i];
    g_baseDir[i] = 0;
    if (!i) { g_baseDir[0] = '/'; g_baseDir[1] = 0; }
}

namespace {
// check и compileInfo тоже видят модули.
char* g_checkSrc = nullptr;
const char* withImports(const char* src) {
    if (g_checkSrc) { heap::kfree(g_checkSrc); g_checkSrc = nullptr; }
    g_checkSrc = expandImports(src);
    return g_checkSrc;
}
}

bool check(const char* src, Out out) {
    g_out = out; resetAll();
    src = withImports(src);
    if (!src) return false;
    bool ok = compileAll(src);
    if (ok) emit_("OK: no syntax errors\n");
    freeAll();
    return ok;
}
bool run(const char* src, Out out) {
    if (!runStart(src, out)) return false;
    for (;;) {
        int st = runStep();
        if (st == YS_DONE) return true;
        if (st == YS_ERROR) return false;
        if (st == YS_WAIT_INPUT) provideInput("");
    }
}

bool runStart(const char* src, Out out) {
    g_out = out; resetAll();
    if (g_srcCopy) { heap::kfree(g_srcCopy); g_srcCopy = nullptr; }
    freeThreads();
    g_srcCopy = expandImports(src);
    if (!g_srcCopy) return false;
    if (!compileAll(g_srcCopy)) { freeAll(); heap::kfree(g_srcCopy); g_srcCopy = nullptr; g_status = YS_IDLE; return false; }
    host::scriptBegin();
    execSetup();
    g_status = YS_RUNNING;
    return true;
}

// Шаг одного потока: прежняя логика сна и ввода, только состояние своё.
int stepThread(int t, int budget) {
    loadThread(t);
    g_status = g_th[t].status;
    if (g_status == YS_WAIT_TIME) {
        if (host::ticks() < g_wakeTick) { saveThread(t); return g_status; }
        g_suspend = 0; push(vNone()); g_status = YS_RUNNING;
    } else if (g_status == YS_WAIT_INPUT) {
        if (!g_inputReady) { saveThread(t); return g_status; }
        g_suspend = 0; g_inputReady = false; push(vStr(dupStr(g_inputBuf, slen(g_inputBuf)))); g_status = YS_RUNNING;
    }
    int st = g_status == YS_RUNNING ? stepVM(budget) : g_status;
    g_suspend = 0;
    saveThread(t);
    g_th[t].status = st;
    return st;
}

int runStep() {
    if (!active()) return g_status;
    int alive = 0;
    for (int t = 0; t < MAX_THREADS; ++t) if (g_th[t].used && g_th[t].status != YS_DONE) ++alive;
    int budget = STEP_BUDGET / (alive ? alive : 1);
    bool running = false, input = false;
    for (int t = 0; t < MAX_THREADS; ++t) {
        if (!g_th[t].used || g_th[t].status == YS_DONE) continue;
        int st = stepThread(t, budget);
        if (st == YS_ERROR) { finishRun(); return YS_ERROR; }
        if (st == YS_RUNNING) running = true;
        if (st == YS_WAIT_INPUT) input = true;
    }
    loadThread(0);
    bool any = false;
    for (int t = 0; t < MAX_THREADS; ++t) if (g_th[t].used && g_th[t].status != YS_DONE) any = true;
    // Программа кончается, когда кончились все её потоки.
    if (!any) { finishRun(); return YS_DONE; }
    g_status = running ? YS_RUNNING : input ? YS_WAIT_INPUT : YS_WAIT_TIME;
    return g_status;
}

bool active() { return g_status == YS_RUNNING || g_status == YS_WAIT_INPUT || g_status == YS_WAIT_TIME; }
bool waitingInput() { return g_status == YS_WAIT_INPUT; }
void provideInput(const char* line) {
    int i = 0; for (; line[i] && i < (int)sizeof(g_inputBuf) - 1; ++i) g_inputBuf[i] = line[i];
    g_inputBuf[i] = 0; g_inputReady = true;
}
void postEvent(int type, int a, int b) { evPush(type, a, b); }
void stop() { if (active()) { emit_("\n[остановлено]\n"); finishRun(); } }
bool compileInfo(const char* src, Out out) {
    g_out = out; resetAll();
    src = withImports(src);
    if (!src) return false;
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
}
