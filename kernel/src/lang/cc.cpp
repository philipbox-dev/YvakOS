// ЫвакОС - ЫвакCC: сборка образа (см. cc.hpp, устройство в cc_impl.hpp).
// Образ: [код][строки][данные][куча]. Всё адресуется относительно rip, поэтому образ
// работает с любого адреса: и в слоте процесса, и в тесте на хосте.
#include "cc_impl.hpp"
#include "../mem/heap.hpp"
#include "../lib/new.hpp"
#include "../lib/string.h"

namespace yvak::cc {
extern const char* const LIBRARY;

namespace {
constexpr u64 HEAP_BYTES = 1ull << 20;
constexpr int ERR_CAP = 256;

i64 align16(i64 v) { return (v + 15) & ~15ll; }

void initTypes(C& c) {
    auto mk = [&](Kind k, int size, bool uns) { Type* t = c.newType(k, size, size ? size : 1); t->uns = uns; return t; };
    c.tVoid = mk(TY_VOID, 0, false); c.tVoid->complete = false;
    c.tChar = mk(TY_CHAR, 1, false); c.tUChar = mk(TY_CHAR, 1, true);
    c.tShort = mk(TY_SHORT, 2, false); c.tUShort = mk(TY_SHORT, 2, true);
    c.tInt = mk(TY_INT, 4, false); c.tUInt = mk(TY_INT, 4, true);
    c.tLong = mk(TY_LONG, 8, false); c.tULong = mk(TY_LONG, 8, true);
    c.tDouble = mk(TY_DOUBLE, 8, false);
}

// После main: выход с её результатом. Шесть значений как у __syscall: 0, код, нули.
void emitStart(C& c, int mainFi) {
    // Функция с ... копирует к себе все места под аргументы, даже пустые. Без запаса
    // над кадром main такой вызов читал бы за верхом стека: exit() без числа падал.
    c.b3(0x48, 0x81, 0xEC); c.d32(VA_FRAME);    // sub rsp, запас
    for (int i = 0; i < c.nthunks; ++i) { c.b(0xE8); c.d32(c.thunks[i] - (c.here() + 4)); }
    c.callFunc(mainFi);
    c.b3(0x48, 0x89, 0xC7);                     // mov rdi, rax
    c.movImm(0); c.pushRax();
    c.b3(0x48, 0x89, 0xF8); c.pushRax();        // mov rax, rdi
    for (int i = 0; i < 4; ++i) { c.movImm(0); c.pushRax(); }
    c.syscall(6);
    c.b2(0x0F, 0x0B);                           // ud2: сюда не возвращаются
}

bool link(C& c, u8** outBuf, u64* outSize) {
    u32 codeLen = c.code.len;
    i64 rodataAt = codeLen;
    i64 dataAt = align16(rodataAt + c.rodata.len);
    i64 heapAt = align16(dataAt + c.dataSize);
    u64 total = (u64)(heapAt + (i64)HEAP_BYTES);
    for (int i = 0; i < c.nfix && !c.err; ++i) {
        const Fixup& f = c.fix[i];
        i64 target = 0;
        switch (f.kind) {
            case FIX_CALL: {
                const Func& fn = c.funcs[f.target];
                if (fn.off < 0) {
                    Token t{}; t.line = f.line; t.s = fn.name; t.len = fn.len;
                    c.errorAt(t, "функция вызвана, но нигде не описана");
                    return false;
                }
                target = fn.off;
                break;
            }
            case FIX_RODATA: target = rodataAt + f.target; break;
            case FIX_DATA: target = dataAt + f.target; break;
            case FIX_HEAP: target = heapAt + (f.target ? (i64)HEAP_BYTES : 0); break;
        }
        c.code.put32(f.at, (u32)(target - (i64)(f.at + 4)));
    }
    if (c.err || !outBuf) return !c.err;
    u8* buf = static_cast<u8*>(heap::kmalloc(total));
    if (!buf) { Token t{}; c.errorAt(t, "не хватило памяти на образ программы"); return false; }
    memset(buf, 0, total);
    memcpy(buf, c.code.d, codeLen);
    if (c.rodata.len) memcpy(buf + rodataAt, c.rodata.d, c.rodata.len);
    *outBuf = buf;
    if (outSize) *outSize = total;
    return true;
}

bool run(C& c, const char* src, u8** outBuf, u64* outSize) {
    initTypes(c);
    if (!tokenize(c.a, LIBRARY, src, c.tk, c.ntk, c.errBuf, c.errCap)) { c.err = true; return false; }
    u32 toStart = c.jmp();
    c.program();
    if (c.err) return false;
    int mainFi = c.findFunc("main", 4);
    if (mainFi < 0 || c.funcs[mainFi].off < 0) { Token t{}; t.line = 1; c.errorAt(t, "нет функции main"); return false; }
    c.patch(toStart);
    emitStart(c, mainFi);
    if (c.a.failed || c.code.failed || c.rodata.failed) { Token t{}; c.errorAt(t, "не хватило памяти"); return false; }
    return link(c, outBuf, outSize);
}
}

bool compileEx(const char* src, const Options& opt, u8** outBuf, u64* outSize, Out errOut) {
    void* mem = heap::kmalloc(sizeof(C));
    char* errBuf = static_cast<char*>(heap::kmalloc(ERR_CAP));
    if (!mem || !errBuf) { if (mem) heap::kfree(mem); if (errBuf) heap::kfree(errBuf); if (errOut) errOut("ЫвакCC: мало памяти"); return false; }
    C* c = new (mem) C();
    errBuf[0] = 0;
    c->errBuf = errBuf; c->errCap = ERR_CAP;
    c->hostSyscall = opt.hostSyscall;
    bool ok = run(*c, src ? src : "", outBuf, outSize);
    if (!ok && errOut) errOut(errBuf[0] ? errBuf : "ошибка компиляции");
    c->code.release(); c->rodata.release(); c->a.release();
    c->~C();
    heap::kfree(mem);
    heap::kfree(errBuf);
    return ok;
}

bool check(const char* src, Out out) { return compileEx(src, Options(), nullptr, nullptr, out); }
bool compile(const char* src, u8** outBuf, u64* outSize, Out errOut) { return compileEx(src, Options(), outBuf, outSize, errOut); }
}
