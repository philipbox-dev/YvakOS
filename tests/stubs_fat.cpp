// Заглушки для хостового теста fs/vfat.cpp: диск - файл-образ.
#include "../kernel/src/drivers/blk.hpp"
#include "../kernel/src/drivers/rtc.hpp"
#include "../kernel/src/mem/heap.hpp"
#include "../kernel/src/sched/sched.hpp"
#include <cstdio>
#include <cstdlib>
#include <unistd.h>

int g_fd = -1;
long g_writes = 0;

namespace yvak::blk {
bool readDev(int, u64 lba, void* buf, u32 count) { return pread(g_fd, buf, (size_t)count * 512, (off_t)lba * 512) == (ssize_t)count * 512; }
bool writeDev(int, u64 lba, const void* buf, u32 count) { ++g_writes; return pwrite(g_fd, buf, (size_t)count * 512, (off_t)lba * 512) == (ssize_t)count * 512; }
}
namespace yvak::rtc {
DateTime now() { return DateTime{ 2026, 10, 28, 12, 34, 56, 3 }; }
DateTime local() { return DateTime{ 2026, 10, 28, 15, 34, 56, 3 }; }
int tzOffset() { return 180; }
u64 toEpoch(const DateTime& t) { return (u64)(t.year - 1970) * 31556952ull + (u64)t.month * 2629746ull + (u64)t.day * 86400ull; }
}
namespace yvak::heap {
void* kmalloc(u64 n) { return malloc(n ? n : 1); }
void kfree(void* p) { free(p); }
}
namespace yvak::sched { void yield() {} }
namespace yvak::sched { int current() { return 0; } }
namespace yvak::sched { int noteLocked(void*, yvak::u8) { return 0; } void noteUnlocked(void*, yvak::u8, int) {} }
namespace yvak::klog { void f(const char*, ...) {} }
