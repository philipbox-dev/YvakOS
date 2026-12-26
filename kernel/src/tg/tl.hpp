// ЫвакОС - TL, язык всех сообщений Telegram. Разбор идёт по таблице из tl.bin:
// ответ любого вида превращается в дерево, а поле берётся по имени.
#pragma once
#include "../types.h"
#include "tl_ids.hpp"

namespace yvak::tg {
enum Kind : u8 { K_INT, K_LONG, K_DOUBLE, K_BYTES, K_BOOL, K_TRUE, K_I128, K_I256, K_OBJ, K_VEC, K_FLAGS, K_NONE = 0xFF };
constexpr u32 C_VECTOR = 0x1cb5c415;

bool tlInit(const u8* table, u64 size);
const char* tlName(u32 id);

// Память дерева: одним куском отдаётся и одним куском освобождается. Сообщения
// живут ровно столько, сколько идёт разбор, считать каждое мелкое поле незачем.
class Arena {
public:
    Arena() = default;
    ~Arena();
    Arena(const Arena&) = delete;
    Arena& operator=(const Arena&) = delete;
    void* get(u64 n);
private:
    struct Chunk { Chunk* next; u64 used, cap; };
    Chunk* head_ = nullptr;
};

struct Obj;
struct Vec;
struct Bytes { const u8* p; u32 n; };
struct Val {
    u8 kind;
    union { i64 i; double d; Bytes b; const Obj* o; const Vec* v; };
};
struct Vec { int n; const Val* items; };

struct Obj {
    u32 id;
    int nf;
    const Val* f;
    const void* ctor;
    const Val* get(const char* name) const;
    bool has(const char* name) const { return get(name) != nullptr; }
    i64 num(const char* name, i64 def = 0) const;
    // Строка с нулём на конце, отсутствующая становится "".
    const char* str(const char* name) const;
    Bytes bytes(const char* name) const;
    const Obj* obj(const char* name) const;
    const Vec* vec(const char* name) const;
    bool flag(const char* name) const { return num(name, 0) != 0; }
};

struct Reader {
    const u8* p;
    const u8* end;
    bool ok = true;
    Reader(const void* d, u64 n) : p((const u8*)d), end((const u8*)d + n) {}
    u64 left() const { return (u64)(end - p); }
    u32 u32le();
    i64 i64le();
    bool raw(void* out, u64 n);
    Bytes bytes();
};

const Obj* tlParse(Reader& r, Arena& a);

// Что отправляем. Память растёт сама, при нехватке ok() становится false.
class Out {
public:
    Out() = default;
    ~Out();
    Out(const Out&) = delete;
    Out& operator=(const Out&) = delete;
    Out& u32le(u32 v);
    Out& i64le(i64 v);
    Out& raw(const void* d, u64 n);
    Out& bytes(const void* d, u64 n);
    Out& str(const char* s);
    Out& boolean(bool v) { return u32le(v ? C_boolTrue : C_boolFalse); }
    Out& vec(u32 n) { u32le(C_VECTOR); return u32le(n); }
    const u8* data() const { return p_; }
    u32 size() const { return n_; }
    bool ok() const { return ok_; }
private:
    bool room(u64 n);
    u8* p_ = nullptr;
    u32 n_ = 0, cap_ = 0;
    bool ok_ = true;
};
}
