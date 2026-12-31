// ЫвакОС - то, что QuickJS и musl ждут от стандартной библиотеки Си.

#include "../mem/heap.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../drivers/rtc.hpp"
#include "../cpu/pit.hpp"
#include <stdarg.h>

extern "C" {
#include "../../third_party/quickjs/dtoa.h"
}

using namespace yvak;

struct yvak_FILE { int fd; };

extern "C" {

int errno = 0;
static yvak_FILE g_out{1}, g_err{2};
yvak_FILE* stdout = &g_out;
yvak_FILE* stderr = &g_err;

void* malloc(usize n) {
    u64* p = static_cast<u64*>(heap::kmalloc(n + 16));
    if (!p) return nullptr;
    p[0] = n;
    return p + 2;
}

void free(void* p) {
    if (p) heap::kfree(static_cast<u64*>(p) - 2);
}

usize malloc_usable_size(void* p) { return p ? static_cast<u64*>(p)[-2] : 0; }

void* calloc(usize n, usize m) {
    usize t = n * m;
    if (m && t / m != n) return nullptr;
    void* p = malloc(t);
    if (p) memset(p, 0, t);
    return p;
}

void* realloc(void* p, usize n) {
    if (!p) return malloc(n);
    if (!n) { free(p); return nullptr; }
    usize old = malloc_usable_size(p);
    if (n <= old && n >= old / 2) { static_cast<u64*>(p)[-2] = n; return p; }
    void* q = malloc(n);
    if (!q) return nullptr;
    memcpy(q, p, old < n ? old : n);
    free(p);
    return q;
}

[[noreturn]] void abort(void) {
    klog::f("js: abort\n");
    for (;;) asm volatile("cli; hlt");
}

[[noreturn]] void exit(int) { abort(); }

[[noreturn]] void yvak_assert_fail(const char* e, const char* file, int line) {
    klog::f("js: assert %s (%s:%d)\n", e, file, line);
    abort();
}

int abs(int v) { return v < 0 ? -v : v; }
long labs(long v) { return v < 0 ? -v : v; }
long long llabs(long long v) { return v < 0 ? -v : v; }
char* getenv(const char*) { return nullptr; }

void* memchr(const void* s, int c, usize n) {
    const u8* p = static_cast<const u8*>(s);
    for (usize i = 0; i < n; ++i) if (p[i] == (u8)c) return const_cast<u8*>(p + i);
    return nullptr;
}
char* strchr(const char* s, int c) {
    for (;; ++s) { if (*s == (char)c) return const_cast<char*>(s); if (!*s) return nullptr; }
}
char* strrchr(const char* s, int c) {
    const char* r = nullptr;
    for (;; ++s) { if (*s == (char)c) r = s; if (!*s) return const_cast<char*>(r); }
}
char* strstr(const char* h, const char* n) {
    usize l = strlen(n);
    if (!l) return const_cast<char*>(h);
    for (; *h; ++h) if (!strncmp(h, n, l)) return const_cast<char*>(h);
    return nullptr;
}
char* strcpy(char* d, const char* s) { char* r = d; while ((*d++ = *s++)) {} return r; }
char* strncpy(char* d, const char* s, usize n) { usize i = 0; for (; i < n && s[i]; ++i) d[i] = s[i]; for (; i < n; ++i) d[i] = 0; return d; }
char* strcat(char* d, const char* s) { strcpy(d + strlen(d), s); return d; }
char* strdup(const char* s) { usize l = strlen(s) + 1; char* d = static_cast<char*>(malloc(l)); if (d) memcpy(d, s, l); return d; }
int atoi(const char* s) {
    while (*s == ' ' || *s == '\t') ++s;
    bool neg = *s == '-'; if (*s == '-' || *s == '+') ++s;
    int v = 0; while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}
long strtol(const char* s, char** end, int base) {
    while (*s == ' ' || *s == '\t' || *s == '\n') ++s;
    bool neg = *s == '-'; if (*s == '-' || *s == '+') ++s;
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] | 32) == 'x') { s += 2; base = 16; }
    else if (base == 0) base = s[0] == '0' ? 8 : 10;
    long v = 0;
    for (;; ++s) {
        int d = *s >= '0' && *s <= '9' ? *s - '0' : (*s | 32) >= 'a' && (*s | 32) <= 'z' ? (*s | 32) - 'a' + 10 : 99;
        if (d >= base) break;
        v = v * base + d;
    }
    if (end) *end = const_cast<char*>(s);
    return neg ? -v : v;
}

double strtod(const char* s, char** end) {
    JSATODTempMem tmp;
    const char* next = s;
    double v = js_atod(s, &next, 10, 0, &tmp);
    if (end) *end = const_cast<char*>(next);
    return v;
}

void qsort(void* base, usize n, usize sz, int (*cmp)(const void*, const void*)) {
    u8* b = static_cast<u8*>(base);
    u8 t[256];
    for (usize i = 1; i < n; ++i)
        for (usize j = i; j > 0 && cmp(b + (j - 1) * sz, b + j * sz) > 0; --j) {
            for (usize k = 0; k < sz; k += sizeof(t)) {
                usize c = sz - k < sizeof(t) ? sz - k : sizeof(t);
                memcpy(t, b + (j - 1) * sz + k, c);
                memcpy(b + (j - 1) * sz + k, b + j * sz + k, c);
                memcpy(b + j * sz + k, t, c);
            }
        }
}

// ---- printf ----

struct Out { char* buf; usize cap, n; };
static void put(Out& o, char c) { if (o.n + 1 < o.cap) o.buf[o.n] = c; ++o.n; }

static void putNum(Out& o, u64 v, int base, bool upper, bool neg, int width, int prec, bool left, bool zero, char plus) {
    char t[32]; int k = 0;
    const char* dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    do { t[k++] = dig[v % base]; v /= base; } while (v);
    while (k < prec) t[k++] = '0';
    char sign = neg ? '-' : plus;
    int len = k + (sign ? 1 : 0);
    if (!left && !zero) for (int i = len; i < width; ++i) put(o, ' ');
    if (sign) put(o, sign);
    if (!left && zero) for (int i = len; i < width; ++i) put(o, '0');
    while (k) put(o, t[--k]);
    if (left) for (int i = len; i < width; ++i) put(o, ' ');
}

static void putFloat(Out& o, double d, int prec, int width, bool left) {
    char t[64]; int k = 0;
    if (prec < 0) prec = 6;
    if (prec > 17) prec = 17;
    if (d != d) { t[k++] = 'n'; t[k++] = 'a'; t[k++] = 'n'; }
    else {
        if (d < 0) { t[k++] = '-'; d = -d; }
        if (d > 1e18) { t[k++] = 'i'; t[k++] = 'n'; t[k++] = 'f'; }
        else {
            double m = 1; for (int i = 0; i < prec; ++i) m *= 10;
            u64 v = (u64)(d * m + 0.5);
            u64 ip = v / (u64)m, fp = v % (u64)m;
            char n[24]; int nk = 0; do { n[nk++] = (char)('0' + ip % 10); ip /= 10; } while (ip);
            while (nk) t[k++] = n[--nk];
            if (prec) {
                t[k++] = '.';
                char f[20]; for (int i = prec - 1; i >= 0; --i) { f[i] = (char)('0' + fp % 10); fp /= 10; }
                for (int i = 0; i < prec; ++i) t[k++] = f[i];
            }
        }
    }
    if (!left) for (int i = k; i < width; ++i) put(o, ' ');
    for (int i = 0; i < k; ++i) put(o, t[i]);
    if (left) for (int i = k; i < width; ++i) put(o, ' ');
}

int vsnprintf(char* buf, usize cap, const char* f, va_list ap) {
    Out o{buf, cap, 0};
    for (; *f; ++f) {
        if (*f != '%') { put(o, *f); continue; }
        ++f;
        bool left = false, zero = false, alt = false; char plus = 0;
        for (;; ++f) {
            if (*f == '-') left = true;
            else if (*f == '0') zero = true;
            else if (*f == '+') plus = '+';
            else if (*f == ' ') { if (!plus) plus = ' '; }
            else if (*f == '#') alt = true;
            else break;
        }
        int width = 0, prec = -1;
        if (*f == '*') { width = va_arg(ap, int); if (width < 0) { left = true; width = -width; } ++f; }
        else while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        if (*f == '.') {
            ++f; prec = 0;
            if (*f == '*') { prec = va_arg(ap, int); ++f; }
            else while (*f >= '0' && *f <= '9') prec = prec * 10 + (*f++ - '0');
        }
        int lng = 0;
        for (;; ++f) {
            if (*f == 'l') ++lng;
            else if (*f == 'z' || *f == 'j' || *f == 't') lng = 2;
            else if (*f == 'h' || *f == 'L') {}
            else break;
        }
        switch (*f) {
            case 'd': case 'i': {
                i64 v = lng ? va_arg(ap, i64) : va_arg(ap, int);
                putNum(o, v < 0 ? (u64)(-(v + 1)) + 1 : (u64)v, 10, false, v < 0, width, prec, left, zero, plus);
                break;
            }
            case 'u': case 'x': case 'X': case 'o': {
                u64 v = lng ? va_arg(ap, u64) : va_arg(ap, unsigned);
                int base = *f == 'u' ? 10 : *f == 'o' ? 8 : 16;
                if (alt && base == 16 && v) { put(o, '0'); put(o, *f); }
                putNum(o, v, base, *f == 'X', false, width, prec, left, zero, 0);
                break;
            }
            case 'p': { put(o, '0'); put(o, 'x'); putNum(o, (u64)va_arg(ap, void*), 16, false, false, 0, -1, false, false, 0); break; }
            case 'c': { char c = (char)va_arg(ap, int); if (!left) for (int i = 1; i < width; ++i) put(o, ' '); put(o, c); if (left) for (int i = 1; i < width; ++i) put(o, ' '); break; }
            case 's': {
                const char* s = va_arg(ap, const char*);
                if (!s) s = "(null)";
                int l = 0; while (s[l] && (prec < 0 || l < prec)) ++l;
                if (!left) for (int i = l; i < width; ++i) put(o, ' ');
                for (int i = 0; i < l; ++i) put(o, s[i]);
                if (left) for (int i = l; i < width; ++i) put(o, ' ');
                break;
            }
            case 'f': case 'F': case 'e': case 'g': case 'G': case 'a':
                putFloat(o, va_arg(ap, double), prec, width, left);
                break;
            case '%': put(o, '%'); break;
            case 0: --f; break;
            default: put(o, '%'); put(o, *f); break;
        }
    }
    if (cap) buf[o.n < cap ? o.n : cap - 1] = 0;
    return (int)o.n;
}

int snprintf(char* buf, usize n, const char* f, ...) { va_list ap; va_start(ap, f); int r = vsnprintf(buf, n, f, ap); va_end(ap); return r; }
int sprintf(char* buf, const char* f, ...) { va_list ap; va_start(ap, f); int r = vsnprintf(buf, 1 << 20, f, ap); va_end(ap); return r; }

int vfprintf(yvak_FILE*, const char* f, va_list ap) {
    char b[512];
    int r = vsnprintf(b, sizeof(b), f, ap);
    klog::f("%s", b);
    return r;
}
int fprintf(yvak_FILE* fp, const char* f, ...) { va_list ap; va_start(ap, f); int r = vfprintf(fp, f, ap); va_end(ap); return r; }
int printf(const char* f, ...) { va_list ap; va_start(ap, f); int r = vfprintf(stdout, f, ap); va_end(ap); return r; }
// Файлов у ядра тут нет: заглушки, чтобы чужие библиотеки собрались.
yvak_FILE* fopen(const char*, const char*) { return nullptr; }
int fclose(yvak_FILE*) { return 0; }
int fseek(yvak_FILE*, long, int) { return -1; }
long ftell(yvak_FILE*) { return -1; }
usize fread(void*, usize, usize, yvak_FILE*) { return 0; }
char* fgets(char*, int, yvak_FILE*) { return nullptr; }
int feof(yvak_FILE*) { return 1; }
void rewind(yvak_FILE*) {}
int vsprintf(char* b, const char* f, va_list ap) { return vsnprintf(b, (size_t)-1, f, ap); }
extern "C" double frexp(double, int*);
extern "C" double scalbn(double, int);
double ldexp(double x, int n) { return scalbn(x, n); }
float frexpf(float x, int* e) { return (float)frexp((double)x, e); }
float ldexpf(float x, int n) { return (float)ldexp((double)x, n); }
int vprintf(const char* f, va_list ap) { return vfprintf(stdout, f, ap); }
int getchar(void) { return -1; }
int putchar(int c) { char b[2] = { (char)c, 0 }; klog::f("%s", b); return c; }
int fputc(int c, yvak_FILE*) { return putchar(c); }
int putc(int c, yvak_FILE*) { return putchar(c); }
int fputs(const char* s, yvak_FILE*) { klog::f("%s", s); return 0; }
int puts(const char* s) { klog::f("%s\n", s); return 0; }
usize fwrite(const void* p, usize sz, usize n, yvak_FILE*) {
    const char* c = static_cast<const char*>(p);
    usize t = sz * n;
    char b[257];
    for (usize i = 0; i < t;) { usize k = t - i < 256 ? t - i : 256; memcpy(b, c + i, k); b[k] = 0; klog::f("%s", b); i += k; }
    return n;
}
int fflush(yvak_FILE*) { return 0; }

// ---- время ----

struct timespec_ { long tv_sec; long tv_nsec; };
struct timeval_ { long tv_sec; long tv_usec; };
struct tm_ { int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst; long tm_gmtoff; const char* tm_zone; };

// Секунды Unix: rtc::epoch() считает от 2000-01-01.
static const i64 UNIX_2000 = 946684800;

static u64 g_bootUnix = 0, g_bootTicks = 0;
static i64 g_bootShift = 0;
static i64 unixNowUs() {
    u64 hz = pit::hz() ? pit::hz() : 1000;
    if (!g_bootUnix) { g_bootUnix = (u64)(rtc::epoch() + UNIX_2000); g_bootTicks = pit::ticks(); g_bootShift = rtc::shiftMs(); }
    u64 dt = pit::ticks() - g_bootTicks;
    return (i64)g_bootUnix * 1000000 + (i64)(dt * 1000000 / hz) + (rtc::shiftMs() - g_bootShift) * 1000;
}

long time(long* t) { long v = (long)(unixNowUs() / 1000000); if (t) *t = v; return v; }

int gettimeofday(timeval_* tv, void*) {
    i64 us = unixNowUs();
    tv->tv_sec = us / 1000000; tv->tv_usec = us % 1000000;
    return 0;
}

int clock_gettime(int id, timespec_* ts) {
    if (id == 1) {
        u64 hz = pit::hz() ? pit::hz() : 1000, t = pit::ticks();
        ts->tv_sec = (long)(t / hz); ts->tv_nsec = (long)(t % hz * 1000000000ull / hz);
        return 0;
    }
    i64 us = unixNowUs();
    ts->tv_sec = us / 1000000; ts->tv_nsec = us % 1000000 * 1000;
    return 0;
}

static void civil(i64 days, int& y, int& m, int& d) {
    days += 719468;
    i64 era = (days >= 0 ? days : days - 146096) / 146097;
    u64 doe = (u64)(days - era * 146097);
    u64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    i64 yy = (i64)yoe + era * 400;
    u64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    u64 mp = (5 * doy + 2) / 153;
    d = (int)(doy - (153 * mp + 2) / 5 + 1);
    m = (int)(mp < 10 ? mp + 3 : mp - 9);
    y = (int)(yy + (m <= 2));
}

static tm_* fill(long t, tm_* out, long off) {
    i64 s = (i64)t + off;
    i64 days = s >= 0 ? s / 86400 : (s - 86399) / 86400;
    i64 rem = s - days * 86400;
    int y, m, d; civil(days, y, m, d);
    out->tm_year = y - 1900; out->tm_mon = m - 1; out->tm_mday = d;
    out->tm_hour = (int)(rem / 3600); out->tm_min = (int)(rem / 60 % 60); out->tm_sec = (int)(rem % 60);
    out->tm_wday = (int)((days % 7 + 11) % 7);
    static const int CUM[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    out->tm_yday = CUM[m - 1] + d - 1 + (leap && m > 2 ? 1 : 0);
    out->tm_isdst = 0; out->tm_gmtoff = off; out->tm_zone = off ? "LOCAL" : "UTC";
    return out;
}

tm_* gmtime_r(const long* t, tm_* out) { return fill(*t, out, 0); }
tm_* localtime_r(const long* t, tm_* out) { return fill(*t, out, (long)rtc::tzOffset() * 60); }

long mktime(tm_* tm) {
    int y = tm->tm_year + 1900, m = tm->tm_mon + 1;
    y -= m <= 2;
    i64 era = (y >= 0 ? y : y - 399) / 400;
    u64 yoe = (u64)(y - era * 400);
    u64 doy = (153 * (u64)(m > 2 ? m - 3 : m + 9) + 2) / 5 + (u64)tm->tm_mday - 1;
    u64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    i64 days = era * 146097 + (i64)doe - 719468;
    return (long)(days * 86400 + tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec) - (long)rtc::tzOffset() * 60;
}

double difftime(long a, long b) { return (double)(a - b); }

}
