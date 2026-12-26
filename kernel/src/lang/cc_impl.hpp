// ЫвакОС - ЫвакCC изнутри: лексер, типы, генерация кода. Компилятор однопроходный:
// разбор выражения сразу пишет машинный код x86-64, дерева нет. Значение выражения
// всегда в rax; если это lvalue, в rax лежит его адрес, а загрузка откладывается.
#pragma once
#include "cc.hpp"

namespace yvak::cc {

// --- Память: всё, что нужно на время компиляции, берётся из одной арены. ---
struct Arena {
    struct Chunk { Chunk* next; u64 used, cap; };
    Chunk* head = nullptr;
    bool failed = false;
    void* alloc(u64 n);
    char* dup(const char* s, int n);
    void release();
};

struct Bytes {
    u8* d = nullptr; u32 len = 0, cap = 0;
    bool failed = false;
    void push(u8 b);
    void push32(u32 v) { for (int i = 0; i < 4; ++i) push((u8)(v >> (i * 8))); }
    void push64(u64 v) { for (int i = 0; i < 8; ++i) push((u8)(v >> (i * 8))); }
    void put32(u32 at, u32 v) { if (at + 4 <= len) for (int i = 0; i < 4; ++i) d[at + i] = (u8)(v >> (i * 8)); }
    void release();
};

// --- Лексер ---
enum Tok : int {
    TK_EOF = 0, TK_ID = 256, TK_NUM, TK_STR,
    TK_EQ, TK_NE, TK_LE, TK_GE, TK_ANDAND, TK_OROR, TK_SHL, TK_SHR, TK_INC, TK_DEC, TK_ARROW, TK_ELLIPSIS,
    TK_ADDA, TK_SUBA, TK_MULA, TK_DIVA, TK_MODA, TK_ANDA, TK_ORA, TK_XORA, TK_SHLA, TK_SHRA,
};

struct Token {
    int k;
    const char* s; int len;     // текст как в исходнике (для имён)
    int line;
    bool lib;                   // из встроенной библиотеки, а не из программы
    i64 val;                    // число или символ
    bool uns, lng;
    bool flt;                   // число с точкой: в val биты double
    const char* str; int slen;  // строковый литерал после разбора escape
};

// Исходник целиком превращается в массив лексем, #define раскрываются тут же.
bool tokenize(Arena& a, const char* lib, const char* src, Token*& out, int& n, char* err, int errCap);

// --- Типы ---
// double хранится как 64 бита там же, где long (регистр, стек, память); арифметика берёт
// его в xmm0 и xmm1 на одну операцию. float - то же самое, что double.
enum Kind : u8 { TY_VOID, TY_CHAR, TY_SHORT, TY_INT, TY_LONG, TY_PTR, TY_ARR, TY_STRUCT, TY_FUNC, TY_DOUBLE };
struct Type;
struct Member { const char* name; int len; Type* t; int off; Member* next; };
struct Type {
    Kind k;
    bool uns, isUnion, complete, variadic;
    int size, align;
    Type* base;         // указатель, элемент массива, результат функции
    int len;            // длина массива, число параметров
    Member* mem;        // поля структуры, параметры функции
};

struct Var {
    const char* name; int len;
    Type* t;
    bool global;
    i64 off;            // локальная: смещение от rbp; глобальная: смещение в данных
    bool isTypedef, isEnum;
    i64 enumVal;
    Var* next;
};
struct Tag { const char* name; int len; Type* t; Tag* next; };

struct Func {
    const char* name; int len;
    Type* t;
    i64 off;            // -1, пока тела нет
    bool fromLib, used;
    int line;
};

// До шестнадцати аргументов: шесть в регистрах, остальные в стеке. Функция с ...
// складывает все шестнадцать подряд в своём кадре, отсюда VA_FRAME.
constexpr int MAX_ARGS = 16, VA_FRAME = 8 * MAX_ARGS;

enum Fix : u8 { FIX_CALL, FIX_RODATA, FIX_DATA, FIX_HEAP };
struct Fixup { u32 at; Fix kind; i64 target; int line; };

// Значение выражения: тип и то, лежит ли в rax адрес (lvalue) или само значение.
struct Val { Type* t; bool lval; };

// Цикл или switch: куда прыгают break и continue, какие case встретились.
struct Loop {
    static constexpr int CAP = 256;
    u32* breaks; int nb;
    u32* conts; int nc;
    bool isSwitch;
    i64* caseVal; u32* caseAt; int ncase;
    bool hasDefault; u32 defaultAt;
    Loop* outer;
};

struct C {
    Arena a;
    Token* tk = nullptr; int ntk = 0, pos = 0;
    Bytes code, rodata;
    i64 dataSize = 0;
    bool err = false, mute = false;
    char* errBuf = nullptr; int errCap = 0;
    u64 hostSyscall = 0;

    Var* scope[64] = {}; int depth = 0;
    Var* globals = nullptr;
    Tag* tags[64] = {};
    Func* funcs = nullptr; int nfuncs = 0, capFuncs = 0;
    Fixup* fix = nullptr; int nfix = 0, capFix = 0;
    u32* thunks = nullptr; int nthunks = 0, capThunks = 0;

    Type* curFnT = nullptr;
    i64 curRetBuf = -1;          // куда функция кладёт возвращаемую структуру (глобальная память)
    void structArg(Val v, Member* param);
    Val structResult(Type* t);
    i64 frame = 0;
    int nNamed = 0;
    Loop* loop = nullptr;

    // Встроенные типы
    Type *tVoid, *tChar, *tUChar, *tShort, *tUShort, *tInt, *tUInt, *tLong, *tULong, *tDouble;

    // cc_lex/общие
    const Token& cur() const { return tk[pos]; }
    bool is(int k) const { return tk[pos].k == k; }
    bool isWord(const char* w) const;
    bool accept(int k) { if (is(k)) { ++pos; return true; } return false; }
    bool acceptWord(const char* w) { if (isWord(w)) { ++pos; return true; } return false; }
    void expect(int k, const char* what);
    void error(const char* msg);
    void errorAt(const Token& t, const char* msg);

    // cc_emit
    void b(u8 x) { if (!mute) code.push(x); }
    void b2(u8 x, u8 y) { b(x); b(y); }
    void b3(u8 x, u8 y, u8 z) { b(x); b(y); b(z); }
    void d32(u32 v) { if (!mute) code.push32(v); }
    u32 here() const { return code.len; }
    void movImm(i64 v);
    void pushRax() { b(0x50); }
    void popRdi() { b(0x5F); }
    void popReg(int r);
    void load(Type* t);
    void store(Type* t);
    void castTo(Type* from, Type* to);
    void leaLocal(i64 off);
    void leaRip(Fix kind, i64 target);
    u32 jmp();
    u32 jcc(u8 cc);
    void patch(u32 at);
    void patchTo(u32 at, u32 target);
    void jmpTo(u32 target);
    void callFunc(int fi);
    void syscall(int nargs);
    void memcpyRdiRax(int size);
    void prologue(u32& frameFix);
    void epilogue();
    void addFix(Fix kind, i64 target);

    // cc_types
    Type* newType(Kind k, int size, int align);
    Type* ptrTo(Type* base);
    Type* arrayOf(Type* base, int len);
    Type* funcType(Type* ret);
    bool isInt(Type* t) const { return t->k >= TY_CHAR && t->k <= TY_LONG; }
    bool isPtr(Type* t) const { return t->k == TY_PTR || t->k == TY_ARR; }
    bool isFlt(Type* t) const { return t && t->k == TY_DOUBLE; }
    bool isNum(Type* t) const { return isInt(t) || isFlt(t); }
    bool isScalar(Type* t) const { return isInt(t) || t->k == TY_PTR || isFlt(t); }
    Type* arith(Type* a, Type* b);
    bool isTypeStart();
    Type* declSpec(bool* isTypedef, bool* isStatic);
    Type* declarator(Type* base, const Token** name);
    Type* typeSuffix(Type* t);
    Type* typeName();
    Type* structDecl(bool isUnion);
    void enumDecl();

    // Имена
    Var* findVar(const Token& t);
    Var* declare(const Token& name, Type* t, bool global);
    Tag* findTag(const Token& t);
    int  findFunc(const char* s, int len);
    int  addFunc(const Token& name, Type* t, bool fromLib);
    void enterScope() { if (depth < 63) scope[++depth] = nullptr; }
    void leaveScope() { if (depth > 0) scope[depth--] = nullptr; }

    // cc_expr
    Val expr();
    Val assign();
    Val ternary();
    Val binary(int prec);
    Val unary();
    Val postfix(Val v);
    Val primary();
    Val call(const Token& name);
    Val callPtr(Val callee);
    void argsToRegs(int n);
    Val builtin(const Token& name, bool& handled);
    Val rvalue(Val v);
    Type* exprType(bool assignOnly);
    i64 constExpr();
    void condJump(u32& falseFix);
    void incDec(Val v, int delta, bool post);
    void compound(Val v, int op);
    Val arithOp(int op, Val l, Val r, int line);
    Val floatOp(int op, Val l, Val r, bool cmp);

    // cc_decl
    void program();
    void function(Type* t, const Token& name, bool fromLib);
    void globalVar(Type* t, const Token& name);
    void localDecl();
    void initializer(Type* t, i64 off, bool global);
    void stmt();
    void block();
    void ifStmt();
    void whileStmt();
    void doStmt();
    void forStmt();
    void switchStmt();
    void returnStmt();
    void breakCont(bool isBreak);
    void caseLabel(bool isDefault);
    Loop* newLoop(bool isSwitch);
    void endLoop(Loop* l, u32 contTarget);
    int  initCount();
    void zeroLocal(i64 off, int size);
    void addrOf(i64 off, bool global);
    void spill(int reg, i64 off);
};
}
