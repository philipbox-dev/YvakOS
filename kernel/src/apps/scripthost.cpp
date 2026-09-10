// YvakOS - host services for YScript: memory, files, time, raw syscalls.
// Graphics/window services live in gui/gui.cpp (same yvak::host namespace).
#include "../lang/host.hpp"
#include "../mem/heap.hpp"
#include "../fs/ramfs.hpp"
#include "../cpu/pit.hpp"

namespace yvak::host {

namespace {

// --- tracked allocations (so peek/poke can be bounds-checked) ---
constexpr int MAX_ALLOC = 256;
struct Block { u64 addr; u64 size; };
Block g_blocks[MAX_ALLOC]; int g_nblocks = 0;

// --- open files ---
constexpr int MAX_FILES = 32;
struct OpenFile { fs::Node* node; int mode; bool used; };
OpenFile g_files[MAX_FILES];

} // namespace

void scriptBegin() {
    // free any leftovers from a previous run
    for (int i = 0; i < g_nblocks; ++i) if (g_blocks[i].addr) heap::kfree(reinterpret_cast<void*>(g_blocks[i].addr));
    g_nblocks = 0;
    for (int i = 0; i < MAX_FILES; ++i) g_files[i].used = false;
}
void scriptEnd() {
    for (int i = 0; i < g_nblocks; ++i) if (g_blocks[i].addr) heap::kfree(reinterpret_cast<void*>(g_blocks[i].addr));
    g_nblocks = 0;
    for (int i = 0; i < MAX_FILES; ++i) g_files[i].used = false;
}

// ---------------- memory ----------------
u64 memAlloc(u64 n) {
    if (n == 0 || n > (16u * 1024 * 1024)) return 0;
    if (g_nblocks >= MAX_ALLOC) return 0;
    void* p = heap::kmalloc(n);
    if (!p) return 0;
    u8* b = static_cast<u8*>(p);
    for (u64 i = 0; i < n; ++i) b[i] = 0;
    g_blocks[g_nblocks++] = { reinterpret_cast<u64>(p), n };
    return reinterpret_cast<u64>(p);
}
void memFree(u64 addr) {
    for (int i = 0; i < g_nblocks; ++i) if (g_blocks[i].addr == addr) {
        heap::kfree(reinterpret_cast<void*>(addr));
        g_blocks[i] = g_blocks[--g_nblocks];
        return;
    }
}
bool memValid(u64 addr, int width) {
    for (int i = 0; i < g_nblocks; ++i) {
        u64 lo = g_blocks[i].addr, hi = lo + g_blocks[i].size;
        if (addr >= lo && addr + (u64)width <= hi) return true;
    }
    return false;
}
u64 memPeek(u64 addr, int width) {
    if (width == 1) return *reinterpret_cast<volatile u8*>(addr);
    if (width == 2) return *reinterpret_cast<volatile u16*>(addr);
    if (width == 4) return *reinterpret_cast<volatile u32*>(addr);
    return *reinterpret_cast<volatile u64*>(addr);
}
void memPoke(u64 addr, int width, u64 val) {
    if (width == 1) *reinterpret_cast<volatile u8*>(addr) = (u8)val;
    else if (width == 2) *reinterpret_cast<volatile u16*>(addr) = (u16)val;
    else if (width == 4) *reinterpret_cast<volatile u32*>(addr) = (u32)val;
    else *reinterpret_cast<volatile u64*>(addr) = val;
}

// ---------------- files ----------------
int fileOpen(const char* path, int mode) {
    fs::Node* n = fs::resolve(path, fs::root());
    if (mode == 0) { if (!n || n->isDir) return -1; }
    else {
        if (!n) {
            // create in the parent directory
            const char* base = path; for (const char* p = path; *p; ++p) if (*p == '/') base = p + 1;
            // build parent path
            char parent[192]; int pl = (int)(base - path);
            if (pl <= 0) { fs::Node* r = fs::root(); n = fs::createFile(r, base); }
            else { if (pl > 190) pl = 190; for (int i = 0; i < pl; ++i) parent[i] = path[i]; parent[pl] = 0;
                   fs::Node* d = fs::resolve(parent, fs::root()); if (!d) return -1; n = fs::createFile(d, base); }
        }
        if (!n || n->isDir) return -1;
        if (mode == 1) fs::write(n, "", 0, false);   // truncate
    }
    for (int i = 0; i < MAX_FILES; ++i) if (!g_files[i].used) { g_files[i] = { n, mode, true }; return i; }
    return -1;
}
int fileRead(int h, char* buf, int cap) {
    if (h < 0 || h >= MAX_FILES || !g_files[h].used) return -1;
    fs::Node* n = g_files[h].node;
    int len = (int)n->size; if (len > cap - 1) len = cap - 1;
    for (int i = 0; i < len; ++i) buf[i] = n->data[i];
    buf[len] = 0; return len;
}
bool fileWrite(int h, const char* data, int len) {
    if (h < 0 || h >= MAX_FILES || !g_files[h].used) return false;
    bool append = (g_files[h].mode == 2);
    return fs::write(g_files[h].node, data, (u64)len, append);
}
void fileClose(int h) { if (h >= 0 && h < MAX_FILES) g_files[h].used = false; }

// ---------------- time ----------------
u64 ticks() { return pit::ticks(); }
u64 hz() { return pit::hz() ? pit::hz() : 100; }
void sleepMs(u64 ms) {
    u64 h = hz(); u64 target = pit::ticks() + (ms * h) / 1000;
    while (pit::ticks() < target) asm volatile("pause");
}

// ---------------- raw syscall gate ----------------
i64 rawSyscall(i64 n, i64 a, i64 b, i64 /*c*/, i64 /*d*/) {
    switch (n) {
        case 1: return (i64)ticks();
        case 2: return (i64)(ticks() / hz());
        case 3: sleepMs((u64)a); return 0;
        case 4: return (i64)memAlloc((u64)a);
        case 5: memFree((u64)a); return 0;
        case 6: return memValid((u64)a, (int)b) ? (i64)memPeek((u64)a, (int)b) : 0;
        default: return 0;
    }
}

} // namespace yvak::host
