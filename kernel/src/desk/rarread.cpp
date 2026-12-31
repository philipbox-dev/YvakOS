// ЫвакОС - чтение RAR (см. rarread.hpp).
#include "rarread.hpp"
#include "../lib/codepage.hpp"
#include "../lib/string.h"

// Заголовок ya_archive.h тянет за собой чужую libc, поэтому нужное описано здесь.
extern "C" {
struct archive_entry { char name[1024]; unsigned mode; yvak::i64 size; int has_name, encrypted, link; };
ya_rar* ya_rar_open(const void* data, unsigned long n);
int ya_rar_next(ya_rar*, archive_entry*);
int ya_rar_read(ya_rar*, void* out, unsigned long size);
void ya_rar_close(ya_rar*);
}

namespace yvak::desk::rar {
namespace {
constexpr unsigned TYPE = 0170000, DIR = 0040000;
constexpr int NAME_OEM = 2;           // имя без пометки: DOS или уже UTF-8
}
Reader::Reader(const u8* d, u64 n) : r_(ya_rar_open(d, n)) {}
Reader::~Reader() { if (r_) ya_rar_close(r_); }

int Reader::next(Item& it) {
    archive_entry e;
    int k = ya_rar_next(r_, &e);
    int n = (int)strlen(e.name);
    if (e.has_name == NAME_OEM && !codepage::isUtf8(reinterpret_cast<const u8*>(e.name), n))
        n = codepage::toUtf8(reinterpret_cast<const u8*>(e.name), n, codepage::CP866, it.name, sizeof(it.name) - 1);
    else memcpy(it.name, e.name, (u64)n);
    it.name[n] = 0;
    it.size = e.size > 0 ? (u64)e.size : 0;
    it.dir = (e.mode & TYPE) == DIR;
    it.link = e.link != 0;
    it.encrypted = e.encrypted != 0;
    return k;
}
bool Reader::read(void* out, u64 size) { return ya_rar_read(r_, out, size) == 0; }
}
