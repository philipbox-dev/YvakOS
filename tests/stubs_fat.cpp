// Заглушки для хостового теста fs/vfat.cpp: диск - файл-образ.
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include "../kernel/src/drivers/blk.hpp"
#include "../kernel/src/drivers/rtc.hpp"
#include "../kernel/src/mem/heap.hpp"
#include "../kernel/src/sched/sched.hpp"
#include <cstdio>
#include <cstdlib>
#include <unistd.h>

int g_fd = -1;
long g_writes = 0;

// Образ целиком в памяти: сектор читается тысячи раз, и на каждый уходил системный вызов.
static unsigned char* g_map = nullptr;
static size_t g_mapLen = 0;
static bool inImage(yvak::u64 lba, yvak::u32 count) {
    if (!g_map) {
        struct stat st;
        if (fstat(g_fd, &st) || st.st_size <= 0) return false;
        int prot = (fcntl(g_fd, F_GETFL) & O_ACCMODE) == O_RDONLY ? PROT_READ : PROT_READ | PROT_WRITE;
        void* m = mmap(nullptr, (size_t)st.st_size, prot, MAP_SHARED, g_fd, 0);
        if (m == MAP_FAILED) return false;
        g_map = (unsigned char*)m; g_mapLen = (size_t)st.st_size;
    }
    return lba <= g_mapLen / 512 && count <= g_mapLen / 512 - lba;
}
namespace yvak::blk {
bool readDev(int, u64 lba, void* buf, u32 count) { if (!inImage(lba, count)) return false; memcpy(buf, g_map + lba * 512, (size_t)count * 512); return true; }
bool writeDev(int, u64 lba, const void* buf, u32 count) { ++g_writes; if (!inImage(lba, count)) return false; memcpy(g_map + lba * 512, buf, (size_t)count * 512); return true; }
}
namespace yvak::rtc {
DateTime now() { return DateTime{ 2026, 10, 28, 12, 34, 56, 3 }; }
DateTime local() { return DateTime{ 2026, 10, 28, 15, 34, 56, 3 }; }
int tzOffset() { return 180; }
u64 epoch() { return 0; }
DateTime fromEpoch(u64) { return now(); }          // время без перевода поясов то же, что на плате
u64 toEpoch(const DateTime& t) { return (u64)(t.year - 1970) * 31556952ull + (u64)t.month * 2629746ull + (u64)t.day * 86400ull; }
}
namespace yvak::heap {
void* kmalloc(u64 n) { return malloc(n ? n : 1); }
void kfree(void* p) { free(p); }
}
namespace yvak::sched { void yield() {} void nap(yvak::u32) {} }
namespace yvak::sched { int current() { return 0; } }
namespace yvak::sched { int noteLocked(void*, yvak::u8) { return 0; } void noteUnlocked(void*, yvak::u8, int) {} }
namespace yvak::klog { void f(const char*, ...) {} }
