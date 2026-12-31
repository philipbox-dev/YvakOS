// Отложенная запись: медленные обращения к тому не должны идти под общим замком ФС, а файл,
// который удалили, заменили или правили во время записи, не должен пострадать.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include "../kernel/src/fs/writeback.hpp"
#include "../kernel/src/fs/ext.hpp"
#include "../kernel/src/mem/heap.hpp"
#include "../kernel/src/sched/sched.hpp"
#include "../kernel/src/cpu/pit.hpp"
#include "../kernel/src/lib/mutex.hpp"
using namespace yvak;

static int bad = 0;
#define CHECK(x) do { if (!(x)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #x); ++bad; } } while (0)

static u64 g_now = 100000;
static Mutex g_tree;
static bool locked() { return g_tree.depth > 0; }

namespace yvak::heap { void* kmalloc(u64 n) { return malloc(n ? n : 1); } void kfree(void* p) { free(p); } }
namespace yvak::pit { u64 ticks() { return g_now; } }
namespace yvak::klog { void puts(const char*) {} void f(const char*, ...) {} }
namespace yvak::sched {
int current() { return 1; }
void yield() {}
void nap(unsigned ms) { g_now += ms; }
int noteLocked(void*, u8) { return 1; }
void noteUnlocked(void*, u8, int) {}
int create(void (*)(), u64) { return -1; }
void setName(int, const char*) {}
void setAnyCpu(int) {}
}

struct FakeVolume : vol::Volume {
    std::map<u64, std::string> places;
    std::string file;                                     // что видно по записи в каталоге
    u64 next = 10, held = 0;
    int underLock = 0, reserves = 0, settles = 0, wholes = 0, unreserves = 0;
    bool parts = true, failPart = false, failCommit = false, mapDirty = false, far = false;
    std::function<void()> during;
    void note() { if (locked()) ++underLock; }
    u64 rootLoc() override { return 1; }
    bool list(u64, u64, vol::EntryFn, void*) override { return true; }
    i64 read(u64, u64, u64, void*, u64, vol::Cursor*) override { return 0; }
    bool writable() override { return true; }
    u64 totalBytes() override { return 0; }
    u64 freeBytes() override { return 0; }
    bool remote() override { return far; }
    bool reserve(u64 len, u64& loc) override { note(); ++reserves; if (!parts) return false; loc = next++; places[loc].assign(len, '?'); ++held; return true; }
    bool writePart(u64 loc, u64 off, const void* d, u64 n) override {
        note(); CHECK(off % clusterBytes == 0);
        if (failPart) return false;
        places[loc].replace(off, n, static_cast<const char*>(d), n);
        if (during) { auto f = during; during = nullptr; f(); }
        return true;
    }
    bool commit(vol::Dir&, u32, u64 loc, u64 len) override { CHECK(locked()); if (failCommit) return false; file = places[loc]; CHECK(file.size() == len); mapDirty = true; --held; return true; }
    bool settle() override { note(); ++settles; mapDirty = false; return true; }
    void unreserve(u64 loc, u64) override { note(); ++unreserves; --held; places.erase(loc); }
    bool writeFile(vol::Dir&, u32, u64& loc, const void* d, u64 len) override { CHECK(locked()); ++wholes; loc = next++; file.assign(static_cast<const char*>(d), len); return true; }
};

namespace yvak::fs {
Mutex& treeLock() { return g_tree; }
void touch(Node*) {}
bool readOnly(Node*) { return false; }
u64 sizeOf(Node* n) { return n->data ? n->size : n->ext ? n->ext->size : 0; }
bool load(Node*) { return false; }
void keepVersion(Node*) {}
Node* resolve(const char*, Node*) { return nullptr; }
Node* writePath(const char*, const char*, u64) { return nullptr; }
bool write(Node*, const char*, u64, bool) { return false; }
vol::Dir dirOf(Node*) { return {}; }
void keepDir(Node*, const vol::Dir&) {}
bool bigBegin(Node* f, u64 len, BigWrite& b) { u64 loc = 0; if (!f->ext->v->reserve(len, loc)) return false; b.v = f->ext->v; b.loc = loc; b.len = len; return true; }
bool bigPart(BigWrite& b, u64 off, const void* d, u64 n) { return static_cast<vol::Volume*>(b.v)->writePart(b.loc, off, d, n); }
void bigAbort(BigWrite& b) { if (b.v) static_cast<vol::Volume*>(b.v)->unreserve(b.loc, b.len); b = BigWrite{}; }
}

struct Case {
    FakeVolume v;
    fs::Node dir{}, file{};
    fs::Ext de{}, fe{};
    Case() {
        v.clusterBytes = 32768;
        dir.isDir = true; dir.ext = &de; de.v = &v;
        file.parent = &dir; file.flags = fs::NF_EXTERNAL; file.ext = &fe; fe.v = &v;
    }
    ~Case() { fs::forgetWrites(&file); if (file.data) free(file.data); CHECK(!locked()); }
    void put(const std::string& s) { CHECK(fs::writeAt(&file, 0, s.data(), s.size()) && fs::resize(&file, s.size())); }
};
static std::string text(size_t n, int seed) { std::string s(n, 0); for (size_t i = 0; i < n; ++i) s[i] = (char)(i * 7 + (size_t)seed + i / 911); return s; }

int main() {
    const std::string one = text(3000000, 1), two = text(2000, 2);
    { Case c; c.put(one); CHECK(fs::flushFile(&c.file)); CHECK(c.v.file == one && c.v.underLock == 0 && !c.v.mapDirty && c.v.held == 0 && c.fe.size == one.size());
      CHECK(fs::flushFile(&c.file) && c.v.reserves == 1); }
    { Case c; c.put(two); fs::flushWrites(); CHECK(c.v.file == two && c.v.underLock == 0); }
    { Case c; c.put(one); c.v.during = [&] { c.put(two); };                     // правка во время записи
      CHECK(fs::flushFile(&c.file)); CHECK(c.v.file == one); CHECK(fs::flushFile(&c.file)); CHECK(c.v.file == two && c.v.held == 0); }
    { Case c; c.put(one); c.v.during = [&] { fs::forgetWrites(&c.file); };      // удалили во время записи
      CHECK(fs::flushFile(&c.file)); CHECK(c.v.file.empty() && c.v.unreserves == 1 && c.v.held == 0 && c.v.underLock == 0); }
    { Case c; c.put(one); c.v.failPart = true; CHECK(!fs::flushFile(&c.file)); CHECK(c.v.held == 0 && c.v.file.empty());
      c.v.failPart = false; CHECK(fs::flushFile(&c.file) && c.v.file == one); }
    { Case c; c.put(one); c.v.failCommit = true; CHECK(!fs::flushFile(&c.file)); CHECK(c.v.held == 0 && c.v.unreserves == 1); }
    { Case c; c.put(two); c.v.parts = false; CHECK(fs::flushFile(&c.file) && c.v.file == two && c.v.wholes == 1); }   // FAT32
    { Case c; c.put(two); CHECK(fs::flushFile(&c.file)); c.put(""); CHECK(fs::flushFile(&c.file) && c.v.file.empty() && c.v.wholes == 1); }
    { Case c; c.v.far = true; c.put(two); CHECK(fs::flushFile(&c.file) && c.v.file == two); }
    { Case c; c.v.clusterBytes = 1 << 20; c.put(one); CHECK(fs::flushFile(&c.file) && c.v.file == one); }
    printf(bad ? "отложенная запись: провалов %d\n" : "отложенная запись: ок\n", bad);
    return bad != 0;
}
