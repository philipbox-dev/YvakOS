// ЫвакОС - журнал ядра: кольцо + COM1.
#include "klog.hpp"
#include "lock.hpp"
#include "../io.h"
#include "../cpu/pit.hpp"
#include "../fs/journal_names.hpp"

namespace yvak::klog {
namespace {
constexpr u32 CAP = 96 * 1024;
char g_buf[CAP + 1];
u32  g_len = 0;
u64  g_ver = 0;
u64  g_total = 0;   // байт с запуска, вместе с вытесненными
bool g_serial = false;
Lock g_lock;
constexpr u16 COM1 = 0x3F8;

void serialPut(char c) {
    if (!g_serial) return;
    for (int i = 0; i < 100000 && !(io::inb(COM1 + 5) & 0x20); ++i) asm volatile("pause");
    io::outb(COM1, (u8)c);
}

void put(char c) {
    if (g_len >= CAP) {
        u32 cut = CAP / 4;
        while (cut < g_len && g_buf[cut] != '\n') ++cut;
        if (cut < g_len) ++cut;
        for (u32 i = cut; i < g_len; ++i) g_buf[i - cut] = g_buf[i];
        g_len -= cut;
    }
    g_buf[g_len++] = c;
    g_buf[g_len] = 0;
    ++g_total;
    if (c == '\n') serialPut('\r');
    serialPut(c);
}

bool g_lineStart = true;

void putStr(const char* s) {
    for (; *s; ++s) {
        if (g_lineStart) {
            u64 hz = pit::hz() ? pit::hz() : 1000;
            u64 ms = pit::ticks() * 1000 / hz;
            char t[24]; int k = 0;
            t[k++] = '[';
            u64 sec = ms / 1000; char d[20]; int n = 0;
            do { d[n++] = (char)('0' + sec % 10); sec /= 10; } while (sec);
            for (int i = n; i < 5; ++i) t[k++] = ' ';
            while (n) t[k++] = d[--n];
            t[k++] = '.';
            u64 r = ms % 1000; t[k++] = (char)('0' + r / 100); t[k++] = (char)('0' + r / 10 % 10); t[k++] = (char)('0' + r % 10);
            t[k++] = ']'; t[k++] = ' '; t[k] = 0;
            for (int i = 0; t[i]; ++i) put(t[i]);
            g_lineStart = false;
        }
        put(*s);
        if (*s == '\n') g_lineStart = true;
    }
}

void num(char* out, u64 v, int base, bool upper, int width, char pad) {
    const char* dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char t[24]; int n = 0;
    do { t[n++] = dig[v % (u64)base]; v /= (u64)base; } while (v);
    int k = 0;
    for (int i = n; i < width && k < 20; ++i) out[k++] = pad;
    while (n) out[k++] = t[--n];
    out[k] = 0;
}
}

void init() {
    io::outb(COM1 + 7, 0x5A);
    if (io::inb(COM1 + 7) != 0x5A) return;
    io::outb(COM1 + 1, 0x00);
    io::outb(COM1 + 3, 0x80);
    io::outb(COM1 + 0, 0x01);
    io::outb(COM1 + 1, 0x00);
    io::outb(COM1 + 3, 0x03);
    io::outb(COM1 + 2, 0xC7);
    io::outb(COM1 + 4, 0x03);
    g_serial = true;
}

void puts(const char* s) {
    Guard g(g_lock);
    putStr(s);
    ++g_ver;
}

void f(const char* fmt, ...) {
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    vf(fmt, ap);
    __builtin_va_end(ap);
}

void vf(const char* fmt, __builtin_va_list ap) {
    char out[512]; int o = 0;
    auto add = [&](const char* s) { while (*s && o < 510) out[o++] = *s++; };
    for (const char* p = fmt; *p && o < 510; ++p) {
        if (*p != '%') { out[o++] = *p; continue; }
        ++p;
        char pad = ' '; int width = 0; bool lng = false;
        if (*p == '0') { pad = '0'; ++p; }
        while (*p >= '0' && *p <= '9') width = width * 10 + (*p++ - '0');
        while (*p == 'l') { lng = true; ++p; }
        char b[32];
        switch (*p) {
            case 'd': case 'i': {
                i64 v = lng ? __builtin_va_arg(ap, i64) : __builtin_va_arg(ap, int);
                if (v < 0) { out[o++] = '-'; v = -v; }
                num(b, (u64)v, 10, false, width, pad); add(b); break;
            }
            case 'u': { u64 v = lng ? __builtin_va_arg(ap, u64) : __builtin_va_arg(ap, unsigned); num(b, v, 10, false, width, pad); add(b); break; }
            case 'x': case 'X': { u64 v = lng ? __builtin_va_arg(ap, u64) : __builtin_va_arg(ap, unsigned); num(b, v, 16, *p == 'X', width, pad); add(b); break; }
            case 'p': { u64 v = (u64)__builtin_va_arg(ap, void*); add("0x"); num(b, v, 16, false, 16, '0'); add(b); break; }
            case 's': { const char* s = __builtin_va_arg(ap, const char*); add(s ? s : "(null)"); break; }
            case 'c': out[o++] = (char)__builtin_va_arg(ap, int); break;
            case '%': out[o++] = '%'; break;
            default: out[o++] = '%'; if (*p) out[o++] = *p; break;
        }
        if (!*p) break;
    }
    out[o] = 0;
    puts(out);
}

void hexdump(const char* title, const void* data, int len) {
    const u8* d = static_cast<const u8*>(data);
    f("%s (%d байт):\n", title, len);
    for (int i = 0; i < len; i += 16) {
        char line[80]; int o = 0;
        const char* h = "0123456789abcdef";
        for (int j = 0; j < 16 && i + j < len; ++j) { line[o++] = h[d[i + j] >> 4]; line[o++] = h[d[i + j] & 15]; line[o++] = ' '; }
        line[o++] = '\n'; line[o] = 0;
        puts(line);
    }
}

const char* text() { return g_buf; }

u64 total() {
    Guard g(g_lock);
    return g_total;
}

u32 copySince(u64 from, char* out, u32 cap, u64& lost) {
    Guard g(g_lock);
    journal::RingSpan r = journal::ringSince(g_total, g_len, from, cap);
    for (u32 i = 0; i < r.count; ++i) out[i] = g_buf[r.offset + i];
    lost = r.lost;
    return r.count;
}
u64 version() { return g_ver; }
}
