// ЫвакОС - загрузка ELF64 x86-64 в адресное пространство процесса Linux и стек по
// System V ABI (argc, argv, envp, auxv). Статические
// программы, static-pie и динамические (тогда грузим и ld.so из PT_INTERP).
#include "internal.hpp"
#include "vdso.hpp"
#include "../mem/vmm.hpp"
#include "../net/tls.hpp"
#include "../lib/string.h"
#include "../fs/ramfs.hpp"

namespace yvak::lx {
namespace {
struct [[gnu::packed]] Ehdr {
    u8 ident[16]; u16 type, machine; u32 version; u64 entry, phoff, shoff;
    u32 flags; u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct [[gnu::packed]] Phdr { u32 type, flags; u64 offset, vaddr, paddr, filesz, memsz, align; };

constexpr u32 PT_LOAD = 1, PT_INTERP = 3, PT_PHDR = 6;
constexpr u16 ET_EXEC = 2, ET_DYN = 3, EM_X86_64 = 62;
constexpr u64 DYN_BASE = 0x555555554000ull;          // как у Linux для PIE
constexpr u64 STACK_TOP = 0x7FFFFFFFE000ull;
constexpr u64 STACK_SIZE = 8ull << 20;
constexpr u64 MMAP_TOP = 0x7FFF00000000ull;
constexpr u64 INTERP_BASE = 0x7FFF00000000ull;      // ld.so над областью mmap

enum Aux : u64 {
    AT_NULL = 0, AT_PHDR = 3, AT_PHENT = 4, AT_PHNUM = 5, AT_PAGESZ = 6, AT_BASE = 7, AT_FLAGS = 8,
    AT_ENTRY = 9, AT_UID = 11, AT_EUID = 12, AT_GID = 13, AT_EGID = 14, AT_PLATFORM = 15, AT_HWCAP = 16,
    AT_CLKTCK = 17, AT_SECURE = 23, AT_RANDOM = 25, AT_EXECFN = 31, AT_SYSINFO_EHDR = 33,
};

void say(char* err, int cap, const char* s) { int i = 0; for (; s[i] && i < cap - 1; ++i) err[i] = s[i]; err[i] = 0; }
}

namespace {
struct Image { u64 bias = 0, end = 0, phdr = 0, entry = 0; u16 phnum = 0; };

constexpr int MAX_PHDR = 64;

// Байты файла [off, off + n) в память программы: края сегментов, где окном не обойтись.
bool pokeFile(Proc* p, u64 va, Shm* f, u64 off, u64 n) {
    static u8 buf[PAGE];             // под замком exec (g_execLk)
    while (n) {
        u64 k = n < PAGE ? n : PAGE;
        if (shmCopy(f, off, buf, k) != (i64)k || !poke(p, va, buf, k)) return false;
        va += k; off += k; n -= k;
    }
    return true;
}

// Сегмент окном в кэш файла: страницы придут по обращению, код у всех запусков общий.
// Раньше файл целиком читался в память и копировался в каждый процесс.
bool mapSegment(Proc* p, Shm* f, const Phdr& h, u64 va, u8 prot) {
    u64 s = va & ~(PAGE - 1), e = (va + h.memsz + PAGE - 1) & ~(PAGE - 1), fe = (va + h.filesz) & ~(PAGE - 1);
    if ((h.offset & (PAGE - 1)) != (va & (PAGE - 1)) || fe <= s) return false;
    for (int i = 0; i < p->mm->nvma; ++i) if (p->mm->vma[i].start < e && p->mm->vma[i].end > s) return false;
    if (!vmaAddShared(p, s, fe, prot, f, h.offset & ~(PAGE - 1), true)) return false;
    p->mm->vma[vmaFind(p, s)].kind = VK_IMAGE;
    if (fe == e) return true;
    // Хвост файла и .bss: своя память, нули придут сами.
    return vmaAdd(p, fe, e, prot, VK_IMAGE) && pokeFile(p, fe, f, h.offset + (fe - va), va + h.filesz - fe);
}

// Один ELF в память процесса со сдвигом bias (для ET_DYN). interp - путь из PT_INTERP.
bool loadImage(Proc* p, Shm* f, u64 dynBase, Image& im, char* interp, char* err, int errCap) {
    u64 size = shmSize(f);
    Ehdr head;
    const Ehdr* eh = &head;
    if (size < sizeof(Ehdr) || shmCopy(f, 0, &head, sizeof(head)) != (i64)sizeof(head)) { say(err, errCap, "файл слишком короткий для ELF"); return false; }
    if (memcmp(eh->ident, "\x7f" "ELF", 4) || eh->ident[4] != 2 || eh->ident[5] != 1) { say(err, errCap, "не ELF64 little-endian"); return false; }
    if (eh->machine != EM_X86_64) { say(err, errCap, "программа не для x86-64"); return false; }
    if (eh->type != ET_EXEC && eh->type != ET_DYN) { say(err, errCap, "не исполняемый ELF"); return false; }
    static Phdr ph[MAX_PHDR];        // под замком exec (g_execLk)
    u64 phBytes = (u64)eh->phnum * sizeof(Phdr);
    if (eh->phentsize != sizeof(Phdr) || eh->phnum > MAX_PHDR || eh->phoff > size || phBytes > size - eh->phoff ||
        shmCopy(f, eh->phoff, ph, phBytes) != (i64)phBytes) { say(err, errCap, "битые заголовки программы"); return false; }
    if (interp) interp[0] = 0;
    for (int i = 0; i < eh->phnum; ++i)
        if (ph[i].type == PT_INTERP && interp) {
            u64 n = ph[i].filesz < PATH_CAP ? ph[i].filesz : PATH_CAP - 1;
            if (ph[i].offset > size || n > size - ph[i].offset || shmCopy(f, ph[i].offset, interp, n) != (i64)n) { say(err, errCap, "битый PT_INTERP"); return false; }
            interp[n] = 0;
        }
    im.bias = eh->type == ET_DYN ? dynBase : 0;
    im.phnum = eh->phnum;
    for (int i = 0; i < eh->phnum; ++i) {
        const Phdr& h = ph[i];
        if (h.type == PT_PHDR) im.phdr = im.bias + h.vaddr;
        if (h.type != PT_LOAD || !h.memsz) continue;
        if (h.offset + h.filesz < h.offset || h.offset + h.filesz > size || h.filesz > h.memsz) { say(err, errCap, "сегмент за пределами файла"); return false; }
        u64 va = im.bias + h.vaddr;
        if (va < im.bias || va + h.memsz < va || va + h.memsz > USER_TOP) { say(err, errCap, "сегмент вне памяти программы"); return false; }
        u8 prot = (u8)(PR_READ | (h.flags & 2 ? PR_WRITE : 0) | (h.flags & 1 ? PR_EXEC : 0));
        if (va + h.memsz > im.end) im.end = va + h.memsz;
        if (!im.phdr && h.offset <= eh->phoff && eh->phoff < h.offset + h.filesz) im.phdr = va + (eh->phoff - h.offset);
        if (mapSegment(p, f, h, va, prot)) continue;
        // Соседние сегменты бывают на одной странице: область добавляем только на свободные страницы.
        u64 s = va & ~(PAGE - 1), e = (va + h.memsz + PAGE - 1) & ~(PAGE - 1);
        for (u64 a = s; a < e;) {
            int k = vmaFind(p, a);
            if (k >= 0) { p->mm->vma[k].prot |= prot; a = p->mm->vma[k].end; continue; }
            u64 b = a + PAGE;
            while (b < e && vmaFind(p, b) < 0) b += PAGE;
            vmaAdd(p, a, b, prot, VK_IMAGE);
            a = b;
        }
        if (!pokeFile(p, va, f, h.offset, h.filesz)) { say(err, errCap, "нет памяти под программу"); return false; }
    }
    if (!im.end) { say(err, errCap, "в программе нет загружаемых сегментов"); return false; }
    im.entry = im.bias + eh->entry;
    if (im.entry >= USER_TOP) { say(err, errCap, "точка входа вне памяти программы"); return false; }
    return true;
}
}

bool loadElf(Proc* p, Shm* file, int argc, const char* const* argv,
             int envc, const char* const* envp, u64& entryOut, u64& spOut, char* err, int errCap) {
    Image im, ld;
    char interp[PATH_CAP];
    if (!loadImage(p, file, DYN_BASE, im, interp, err, errCap)) return false;
    u64 entry = im.entry;
    if (interp[0]) {
        char real[PATH_CAP];
        fs::Node* n = static_cast<fs::Node*>(lookupLinux(p, interp, true, real));
        Shm* loader = n && !n->isDir ? fileCache(n, real) : nullptr;
        if (!loader) {
            say(err, errCap, "нет загрузчика ");
            int l = (int)strlen(err); for (int i = 0; interp[i] && l < errCap - 1; ++i) err[l++] = interp[i]; err[l] = 0;
            return false;
        }
        bool ok = loadImage(p, loader, INTERP_BASE, ld, nullptr, err, errCap);
        shmPut(loader);
        if (!ok) return false;
        entry = ld.entry;
    }

    p->mm->brkStart = p->mm->brkCur = (im.end + PAGE - 1) & ~(PAGE - 1);
    p->mm->mmapTop = MMAP_TOP;
    if (!vmaAdd(p, STACK_TOP - STACK_SIZE, STACK_TOP, PR_READ | PR_WRITE, VK_STACK)) { say(err, errCap, "стек не встал"); return false; }

    // Стек: наверху строки и 16 случайных байт, ниже указатели. rsp на входе кратен 16.
    u64 sp = STACK_TOP;
    auto pushBytes = [&](const void* d, u64 n) -> u64 { sp -= n; poke(p, sp, d, n); return sp; };
    auto pushStr = [&](const char* s) -> u64 { return pushBytes(s, strlen(s) + 1); };
    u64 execfn = pushStr(p->exe[0] ? p->exe : argv && argc ? argv[0] : p->name);
    u64 platform = pushStr("x86_64");
    u8 rnd[16]; net::tls::randomBytes(rnd, 16);
    u64 random = pushBytes(rnd, 16);
    constexpr int MAXA = 512;
    static u64 av[MAXA], ev[MAXA];   // под замком exec (g_execLk)
    if (argc > MAXA) argc = MAXA;
    if (envc > MAXA) envc = MAXA;
    for (int i = argc - 1; i >= 0; --i) av[i] = pushStr(argv[i]);
    for (int i = envc - 1; i >= 0; --i) ev[i] = pushStr(envp[i]);
    sp &= ~15ull;
    u64 vdso = mapVdso(p);
    u64 aux[][2] = {
        { AT_SYSINFO_EHDR, vdso },
        { AT_PHDR, im.phdr }, { AT_PHENT, sizeof(Phdr) }, { AT_PHNUM, im.phnum }, { AT_PAGESZ, PAGE },
        { AT_BASE, interp[0] ? ld.bias : 0 }, { AT_FLAGS, 0 }, { AT_ENTRY, im.entry }, { AT_UID, 0 }, { AT_EUID, 0 },
        { AT_GID, 0 }, { AT_EGID, 0 }, { AT_PLATFORM, platform }, { AT_HWCAP, 0x178bfbff }, { AT_CLKTCK, 100 },
        { AT_SECURE, 0 }, { AT_RANDOM, random }, { AT_EXECFN, execfn }, { AT_NULL, 0 },
    };
    u64 words = 1 + (u64)argc + 1 + (u64)envc + 1 + sizeof(aux) / 8;
    if (words & 1) sp -= 8;                 // чтобы rsp (на argc) был кратен 16
    sp -= words * 8;
    u64 w = sp;
    auto put = [&](u64 v) { poke(p, w, &v, 8); w += 8; };
    put((u64)argc);
    for (int i = 0; i < argc; ++i) put(av[i]);
    put(0);
    for (int i = 0; i < envc; ++i) put(ev[i]);
    put(0);
    for (auto& a : aux) { put(a[0]); put(a[1]); }
    entryOut = entry;
    spOut = sp;
    return true;
}
}
