// Минимальный статический компоновщик YDK. ELF64 little-endian, ET_REL.
// Внешних символов нет, все службы ядра доступны через YvApi.
#include "loader.hpp"
#ifdef YVAK_KERNEL
#include "../lib/string.h"
#else
#include <cstring>
#endif

namespace yvak::ydk {
namespace {
struct Header {
    u8 ident[16];
    u16 type, machine;
    u32 version;
    u64 entry, phoff, shoff;
    u32 flags;
    u16 ehsize, phentsize, phnum, shentsize, shnum, names;
};
struct Section {
    u32 name, type;
    u64 flags, addr, offset, size;
    u32 link, info;
    u64 align, entsize;
};
struct Symbol { u32 name; u8 info, other; u16 section; u64 value, size; };
struct Rela { u64 offset, info; i64 addend; };
static_assert(sizeof(Header)==64 && sizeof(Section)==64 && sizeof(Symbol)==24 && sizeof(Rela)==24);
static_assert(sizeof(YvDriver)==56);
constexpr u32 PROGBITS=1, SYMTAB=2, STRTAB=3, RELA=4, NOBITS=8, REL=9;
constexpr u64 WRITE=1, ALLOC=2, EXEC=4, TLS=0x400, COMPRESSED=0x800;
constexpr unsigned MAX_SECTIONS=128;
bool fits(u64 off, u64 n, u64 total) { return off <= total && n <= total-off; }
template<class T> T read(const u8* p) {
    T v;
    memcpy(&v, p, sizeof(v));
    return v;
}
}

const char* link(const u8* file, usize size, u8* arena, usize capacity, Image& out) {
    if (!file || size < sizeof(Header) || size > (1u<<20)) return "file size";
    Header h = read<Header>(file);
    if (memcmp(h.ident, "\177ELF\2\1\1", 7) || h.type != 1 || h.machine != 62 ||
        h.version != 1 || h.ehsize != sizeof(Header) || h.phnum) return "expected x86-64 ET_REL";
    if (!h.shnum || h.shnum > MAX_SECTIONS || h.names >= h.shnum ||
        h.shentsize != sizeof(Section) || !fits(h.shoff, h.shnum*sizeof(Section), size))
        return "section table";
    auto section = [&](unsigned i) { return read<Section>(file + h.shoff + i*sizeof(Section)); };
    Section names = section(h.names);
    if (names.type != STRTAB || !fits(names.offset, names.size, size)) return "section names";
    u8* addr[MAX_SECTIONS] = {};
    usize used = 0, codeBytes = 0;
    int desc = -1;
    // Код отдельно от данных, чтобы после релокаций закрыть его для записи.
    for (int pass = 0; pass < 2; ++pass) {
        for (unsigned i = 1; i < h.shnum; ++i) {
            Section s = section(i);
            if (s.type != NOBITS && !fits(s.offset, s.size, size)) return "section bounds";
            if (!(s.flags & ALLOC) || bool(s.flags & EXEC) != (pass == 0)) continue;
            if ((s.type != PROGBITS && s.type != NOBITS) || (s.flags & (TLS|COMPRESSED)) ||
                (!pass && ((s.flags & WRITE) || s.type == NOBITS))) return "unsupported section";
            if (s.align > 4096 || (s.align & (s.align-1))) return "alignment";
            if (s.align) used = (used+s.align-1) & ~(s.align-1);
            if (!fits(used, s.size, capacity)) return "module storage full";
            addr[i] = arena + used;
            if (s.type == NOBITS) memset(addr[i], 0, s.size);
            else memcpy(addr[i], file+s.offset, s.size);
            used += s.size;
            if (fits(s.name, sizeof(".yvdrv"), names.size) &&
                !memcmp(file+names.offset+s.name, ".yvdrv", sizeof(".yvdrv"))) {
                if (desc >= 0 || !pass || s.size != sizeof(YvDriver)) return "invalid .yvdrv";
                desc = i;
            }
        }
        used = (used+4095) & ~usize(4095);
        if (used > capacity) return "module storage full";
        if (!pass) codeBytes = used;
    }
    if (desc < 0) return "missing .yvdrv";
    usize remaining = 16384;
    for (unsigned i = 1; i < h.shnum; ++i) {
        Section r = section(i);
        if (r.type == REL) return "expected RELA";
        if (r.type != RELA) continue;
        if (!r.link || !r.info || r.info >= h.shnum || r.link >= h.shnum || r.entsize != sizeof(Rela) ||
            r.size % sizeof(Rela)) return "relocation table";
        if (!addr[r.info]) continue;
        Section syms = section(r.link);
        if (syms.type != SYMTAB || syms.entsize != sizeof(Symbol) || syms.size % sizeof(Symbol))
            return "symbol table";
        for (usize j = 0; j < r.size; j += sizeof(Rela)) {
            if (!remaining--) return "too many relocations";
            Rela rel = read<Rela>(file+r.offset+j);
            u32 type = (u32)rel.info, idx = rel.info >> 32;
            if (type != 1 && type != 2 && type != 4) return "unsupported relocation";
            if (!fits(rel.offset, type == 1 ? 8 : 4, section(r.info).size) ||
                idx >= syms.size/sizeof(Symbol)) return "relocation bounds";
            Symbol sym = read<Symbol>(file+syms.offset+idx*sizeof(Symbol));
            if (sym.section >= h.shnum || !addr[sym.section] ||
                sym.value > section(sym.section).size) return "undefined symbol";
            u8* dst = addr[r.info]+rel.offset;
            u64 value = (u64)(addr[sym.section]+sym.value) + (u64)rel.addend;
            if (type == 1) memcpy(dst, &value, 8);  // R_X86_64_64
            else {
                value -= (u64)dst;                 // PC32 / PLT32
                if ((u64)(i64)(i32)value != value) return "PC32 overflow";
                memcpy(dst, &value, 4);
            }
        }
    }
    YvDriver d = read<YvDriver>(addr[desc]);
    if (d.abi != YV_ABI || d.size != sizeof(d) || d.reserved) return "driver ABI";
    if (!d.name[0] || d.name[sizeof(d.name)-1]) return "driver name";
    for (char c : d.name) {
        if (!c) break;
        if (c < 33 || c > 126) return "driver name";
    }
    for (unsigned i = 1; i < h.shnum; ++i) {
        if (addr[i] && (section(i).flags & EXEC) && (u64)d.probe-(u64)addr[i] < section(i).size) {
            out = {d, used, codeBytes};
            return nullptr;
        }
    }
    return "probe outside code";
}
}
