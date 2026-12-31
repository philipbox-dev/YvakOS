// ЫвакОС - чтение RAR из памяти поверх libarchive (third_party/libarchive_compat).
#pragma once
#include "../types.h"

struct ya_rar;
namespace yvak::desk::rar {
struct Item {
    char name[1024];
    u64 size;
    bool dir, link, encrypted;
};
class Reader {
public:
    Reader(const u8* d, u64 n);
    ~Reader();
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    bool ok() const { return r_ != nullptr; }
    int  next(Item& it);              // 1 - есть, 0 - конец, -1 - дальше не читается
    bool read(void* out, u64 size);
private:
    ya_rar* r_;
};
}
