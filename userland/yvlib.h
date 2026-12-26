// ЫвакОС - маленькая libc для программ кольца 3: строки, память, printf, куча, rand.
// Всё в одном заголовке и всё static inline: подключил и пользуйся, собирать отдельно
// нечего. Имена с приставкой yv_; если хочется привычных (printf, malloc), перед
// подключением напиши #define YV_SHORT_NAMES.
//
// Куча лежит в самой программе: YV_HEAP_SIZE байт (по умолчанию 256 КБ), можно
// задать своё число до #include. Блоки с заголовком, свободные соседи склеиваются.
#ifndef YVLIB_H
#define YVLIB_H
#include "yvakos.h"
#include <stdarg.h>

#ifndef YV_HEAP_SIZE
#define YV_HEAP_SIZE (256 * 1024)
#endif

// --- строки и память ---
static inline u64 yv_strlen(const char* s) { u64 n = 0; while (s[n]) ++n; return n; }
static inline int yv_strcmp(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return (unsigned char)*a - (unsigned char)*b; }
static inline int yv_strncmp(const char* a, const char* b, u64 n) {
    for (u64 i = 0; i < n; ++i) { if (a[i] != b[i] || !a[i]) return (unsigned char)a[i] - (unsigned char)b[i]; }
    return 0;
}
static inline char* yv_strcpy(char* d, const char* s) { char* r = d; while ((*d++ = *s++)) {} return r; }
// Всегда ставит ноль в конце, в отличие от strncpy из Си.
static inline char* yv_strlcpy(char* d, const char* s, u64 cap) {
    u64 i = 0;
    if (!cap) return d;
    for (; s[i] && i + 1 < cap; ++i) d[i] = s[i];
    d[i] = 0;
    return d;
}
static inline char* yv_strcat(char* d, const char* s) { yv_strcpy(d + yv_strlen(d), s); return d; }
static inline char* yv_strchr(const char* s, int c) { for (; *s; ++s) if (*s == (char)c) return (char*)s; return c ? 0 : (char*)s; }
static inline void* yv_memcpy(void* d, const void* s, u64 n) { u8* a = (u8*)d; const u8* b = (const u8*)s; while (n--) *a++ = *b++; return d; }
static inline void* yv_memmove(void* d, const void* s, u64 n) {
    u8* a = (u8*)d; const u8* b = (const u8*)s;
    if (a < b) { while (n--) *a++ = *b++; }
    else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
static inline void* yv_memset(void* d, int v, u64 n) { u8* a = (u8*)d; while (n--) *a++ = (u8)v; return d; }
static inline int yv_memcmp(const void* x, const void* y, u64 n) {
    const u8* a = (const u8*)x; const u8* b = (const u8*)y;
    for (u64 i = 0; i < n; ++i) if (a[i] != b[i]) return a[i] - b[i];
    return 0;
}
static inline long yv_atol(const char* s) {
    long v = 0; int neg = 0;
    while (*s == ' ' || *s == '\t') ++s;
    if (*s == '-' || *s == '+') neg = *s++ == '-';
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}
static inline int yv_atoi(const char* s) { return (int)yv_atol(s); }

// --- форматирование: %d %i %u %x %X %c %s %p %%, ширина, флаги '-' и '0', l и ll ---
static inline int yv_vsnprintf(char* out, u64 cap, const char* f, va_list ap) {
    u64 k = 0;
#define YV_PUT(ch) do { if (k + 1 < cap) out[k] = (ch); ++k; } while (0)
    for (; *f; ++f) {
        if (*f != '%') { YV_PUT(*f); continue; }
        ++f;
        int left = 0, zero = 0, width = 0, lng = 0;
        for (;; ++f) { if (*f == '-') left = 1; else if (*f == '0') zero = 1; else break; }
        while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        while (*f == 'l') { lng = 1; ++f; }
        char tmp[24]; const char* s = tmp; int len = 0, neg = 0;
        switch (*f) {
            case 'd': case 'i': {
                long v = lng ? va_arg(ap, long) : va_arg(ap, int);
                unsigned long u = v < 0 ? (unsigned long)(-(v + 1)) + 1 : (unsigned long)v;
                neg = v < 0;
                char r[24]; int q = 0;
                do { r[q++] = (char)('0' + u % 10); u /= 10; } while (u);
                while (q) tmp[len++] = r[--q];
                break;
            }
            case 'u': case 'x': case 'X': case 'p': {
                unsigned long u = *f == 'p' ? (unsigned long)va_arg(ap, void*) : lng ? va_arg(ap, unsigned long) : va_arg(ap, unsigned);
                unsigned base = *f == 'u' ? 10 : 16;
                const char* dig = *f == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
                char r[24]; int q = 0;
                do { r[q++] = dig[u % base]; u /= base; } while (u);
                while (q) tmp[len++] = r[--q];
                break;
            }
            case 'c': tmp[0] = (char)va_arg(ap, int); len = 1; break;
            case 's': s = va_arg(ap, const char*); if (!s) s = "(null)"; len = (int)yv_strlen(s); break;
            case '%': tmp[0] = '%'; len = 1; break;
            case 0: --f; continue;
            default: tmp[0] = '%'; tmp[1] = *f; len = 2; break;
        }
        int pad = width - len - neg;
        if (!left && !zero) while (pad-- > 0) YV_PUT(' ');
        if (neg) YV_PUT('-');
        if (!left && zero) while (pad-- > 0) YV_PUT('0');
        for (int i = 0; i < len; ++i) YV_PUT(s[i]);
        if (left) while (pad-- > 0) YV_PUT(' ');
    }
    if (cap) out[k < cap ? k : cap - 1] = 0;
#undef YV_PUT
    return (int)k;
}
static inline int yv_snprintf(char* out, u64 cap, const char* f, ...) {
    va_list ap; va_start(ap, f);
    int n = yv_vsnprintf(out, cap, f, ap);
    va_end(ap);
    return n;
}
// Печать в терминал или консоль ЫвакIDE. Длиннее 1 КБ за раз обрезается.
static inline int yv_printf(const char* f, ...) {
    char b[1024];
    va_list ap; va_start(ap, f);
    int n = yv_vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    yv_print(b, n < (int)sizeof b ? (u64)n : sizeof b - 1);
    return n;
}

// --- куча ---
typedef struct yv_block { u64 size; u64 free; } yv_block;   // size без заголовка
static u8 yv_heap_mem[YV_HEAP_SIZE] __attribute__((aligned(16)));
static int yv_heap_ready = 0;

static inline yv_block* yv_next_block(yv_block* b) { return (yv_block*)((u8*)(b + 1) + b->size); }
static inline int yv_in_heap(yv_block* b) { return (u8*)b < yv_heap_mem + YV_HEAP_SIZE; }

static inline void* yv_malloc(u64 n) {
    if (!yv_heap_ready) {
        yv_block* b = (yv_block*)yv_heap_mem;
        b->size = YV_HEAP_SIZE - sizeof(yv_block);
        b->free = 1;
        yv_heap_ready = 1;
    }
    n = (n + 15) & ~(u64)15;
    if (!n) n = 16;
    for (yv_block* b = (yv_block*)yv_heap_mem; yv_in_heap(b); b = yv_next_block(b)) {
        if (!b->free) continue;
        // Склеиваю свободных соседей прямо при поиске.
        for (yv_block* nb = yv_next_block(b); yv_in_heap(nb) && nb->free; nb = yv_next_block(b)) b->size += sizeof(yv_block) + nb->size;
        if (b->size < n) continue;
        if (b->size >= n + sizeof(yv_block) + 16) {
            yv_block* rest = (yv_block*)((u8*)(b + 1) + n);
            rest->size = b->size - n - sizeof(yv_block);
            rest->free = 1;
            b->size = n;
        }
        b->free = 0;
        return b + 1;
    }
    return 0;
}
static inline void yv_free(void* p) { if (p) ((yv_block*)p - 1)->free = 1; }
static inline void* yv_calloc(u64 n, u64 sz) { void* p = yv_malloc(n * sz); if (p) yv_memset(p, 0, n * sz); return p; }
static inline void* yv_realloc(void* p, u64 n) {
    if (!p) return yv_malloc(n);
    yv_block* b = (yv_block*)p - 1;
    if (b->size >= n) return p;
    void* q = yv_malloc(n);
    if (q) { yv_memcpy(q, p, b->size); yv_free(p); }
    return q;
}

// --- случайные числа (тот же генератор, что в ЫвакСС) ---
static unsigned long yv_rand_state = 1;
static inline void yv_srand(unsigned s) { yv_rand_state = s ? s : 1; }
static inline int yv_rand(void) { yv_rand_state = yv_rand_state * 1103515245 + 12345; return (int)((yv_rand_state >> 16) & 0x7FFF); }
#define YV_RAND_MAX 32767

#ifdef YV_SHORT_NAMES
#define strlen yv_strlen
#define strcmp yv_strcmp
#define strncmp yv_strncmp
#define strcpy yv_strcpy
#define strcat yv_strcat
#define strchr yv_strchr
#define memcpy yv_memcpy
#define memmove yv_memmove
#define memset yv_memset
#define memcmp yv_memcmp
#define atoi yv_atoi
#define atol yv_atol
#define snprintf yv_snprintf
#define vsnprintf yv_vsnprintf
#define printf yv_printf
#define malloc yv_malloc
#define free yv_free
#define calloc yv_calloc
#define realloc yv_realloc
#define rand yv_rand
#define srand yv_srand
#define RAND_MAX YV_RAND_MAX
#endif

#endif
