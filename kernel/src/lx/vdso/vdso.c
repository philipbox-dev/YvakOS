/* ЫвакОС - vDSO для программ Linux: время без системного вызова.
 * Ядро на каждом тике пишет в страницу VVAR время тика и показание TSC; здесь между
 * тиками досчитываем по TSC. Собирается отдельно (Makefile), вкладывается в ядро и
 * отображается каждому процессу по постоянному адресу (lx/vdso.cpp). */
#include <stdint.h>

struct vvar {
    volatile uint32_t seq;      /* нечётный - ядро пишет */
    uint32_t pad;
    uint64_t mono_ns, real_ns;  /* время тика */
    uint64_t tsc;               /* TSC в момент тика */
    uint64_t mult;              /* наносекунд на такт << 32, 0 - TSC не годится */
};
#define VVAR ((const volatile struct vvar*)0x7ffff7fef000ULL)

struct k_timespec { long tv_sec, tv_nsec; };
struct k_timeval { long tv_sec, tv_usec; };

static inline uint64_t rdtsc(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

static long sys2(long n, long a, long b) {
    long r;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b) : "rcx", "r11", "memory");
    return r;
}

static uint64_t now_ns(int real) {
    uint32_t s;
    uint64_t base, t0, mult;
    do {
        s = VVAR->seq;
        __asm__ volatile("" ::: "memory");
        base = real ? VVAR->real_ns : VVAR->mono_ns;
        t0 = VVAR->tsc;
        mult = VVAR->mult;
        __asm__ volatile("" ::: "memory");
    } while ((s & 1) || s != VVAR->seq);
    if (mult) {
        uint64_t d = rdtsc() - t0;
        uint64_t add = (uint64_t)(((unsigned __int128)d * mult) >> 32);
        if (add > 2000000) add = 2000000;     /* не дальше двух тиков: тик мог задержаться */
        base += add;
    }
    return base;
}

int __vdso_clock_gettime(int clk, struct k_timespec* ts) {
    int real;
    switch (clk) {
        case 0: case 5: case 8: real = 1; break;            /* REALTIME, _COARSE, _ALARM */
        case 1: case 4: case 6: case 7: case 9: real = 0; break;   /* MONOTONIC, RAW, COARSE, BOOTTIME */
        default: return (int)sys2(228, clk, (long)ts);
    }
    uint64_t ns = now_ns(real);
    ts->tv_sec = (long)(ns / 1000000000ULL);
    ts->tv_nsec = (long)(ns % 1000000000ULL);
    return 0;
}

int __vdso_gettimeofday(struct k_timeval* tv, void* tz) {
    if (tv) {
        uint64_t ns = now_ns(1);
        tv->tv_sec = (long)(ns / 1000000000ULL);
        tv->tv_usec = (long)(ns % 1000000000ULL / 1000);
    }
    if (tz) { int* z = (int*)tz; z[0] = 0; z[1] = 0; }
    return 0;
}

long __vdso_time(long* t) {
    long s = (long)(now_ns(1) / 1000000000ULL);
    if (t) *t = s;
    return s;
}

int __vdso_clock_getres(int clk, struct k_timespec* ts) { return (int)sys2(229, clk, (long)ts); }

int __vdso_getcpu(unsigned* cpu, unsigned* node, void* unused) {
    (void)unused;
    if (cpu) *cpu = 0;
    if (node) *node = 0;
    return 0;
}

int clock_gettime(int, struct k_timespec*) __attribute__((weak, alias("__vdso_clock_gettime")));
int gettimeofday(struct k_timeval*, void*) __attribute__((weak, alias("__vdso_gettimeofday")));
long time(long*) __attribute__((weak, alias("__vdso_time")));
int clock_getres(int, struct k_timespec*) __attribute__((weak, alias("__vdso_clock_getres")));
int getcpu(unsigned*, unsigned*, void*) __attribute__((weak, alias("__vdso_getcpu")));
