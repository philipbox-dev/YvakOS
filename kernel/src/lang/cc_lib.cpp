// ЫвакОС - библиотека ЫвакCC. Написана на том же Си и компилируется вместе с каждой
// программой: так её видно целиком, и любую функцию можно заменить своей с тем же именем.
#include "cc_impl.hpp"

namespace yvak::cc {
extern const char* const LIBRARY;
const char* const LIBRARY = R"YC(
typedef unsigned long size_t;
#define NULL 0
#define EOF (-1)
#define YV_CANVAS_W 640
#define YV_CANVAS_H 400
#define YV_EV_NONE 0
#define YV_EV_KEY 1
#define YV_EV_MOUSE 2
#define YV_EV_CLICK 3
#define YV_EV_CLOSE 4
#define YV_KEY_ENTER 10
#define YV_KEY_BKSP 8
#define YV_KEY_SPACE 32
#define YV_KEY_TAB 9
#define RAND_MAX 32767

struct yv_event { int type; unsigned code; int x; int y; };
typedef struct yv_event yv_event;

void exit(...) { long* a = __va_start(); __syscall(0, a[0], 0, 0, 0, 0); }
int getpid() { return __syscall(2, 0, 0, 0, 0, 0); }

long strlen(char* s) { long n = 0; while (s[n]) n++; return n; }
char* strcpy(char* d, char* s) { char* r = d; while ((*d++ = *s++)) {} return r; }
char* strncpy(char* d, char* s, long n) { long i = 0; for (; i < n && s[i]; i++) d[i] = s[i]; for (; i < n; i++) d[i] = 0; return d; }
char* strcat(char* d, char* s) { strcpy(d + strlen(d), s); return d; }
int strcmp(char* a, char* b) { while (*a && *a == *b) { a++; b++; } return (unsigned char)*a - (unsigned char)*b; }
int strncmp(char* a, char* b, long n) { for (long i = 0; i < n; i++) { if (a[i] != b[i] || !a[i]) return (unsigned char)a[i] - (unsigned char)b[i]; } return 0; }
char* strchr(char* s, int c) { for (; *s; s++) if (*s == c) return s; return c ? 0 : s; }
char* strstr(char* h, char* n) { long l = strlen(n); for (; *h; h++) if (!strncmp(h, n, l)) return h; return l ? 0 : h; }
void* memcpy(void* d, void* s, long n) { char* a = d; char* b = s; for (long i = 0; i < n; i++) a[i] = b[i]; return d; }
void* memmove(void* d, void* s, long n) { char* a = d; char* b = s; if (a < b) for (long i = 0; i < n; i++) a[i] = b[i]; else for (long i = n - 1; i >= 0; i--) a[i] = b[i]; return d; }
void* memset(void* d, int c, long n) { char* a = d; for (long i = 0; i < n; i++) a[i] = c; return d; }
int memcmp(void* x, void* y, long n) { unsigned char* a = x; unsigned char* b = y; for (long i = 0; i < n; i++) if (a[i] != b[i]) return a[i] - b[i]; return 0; }

int isdigit(int c) { return c >= '0' && c <= '9'; }
int isalpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
int isspace(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
int toupper(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
int tolower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
long abs(long v) { return v < 0 ? -v : v; }
long labs(long v) { return v < 0 ? -v : v; }
long min(long a, long b) { return a < b ? a : b; }
long max(long a, long b) { return a > b ? a : b; }
long atol(char* s) {
    long v = 0; int neg = 0;
    while (isspace(*s)) s++;
    if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    while (isdigit(*s)) v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}
int atoi(char* s) { return atol(s); }

unsigned long __seed = 1;
void srand(unsigned s) { __seed = s; }
int rand() { __seed = __seed * 1103515245 + 12345; return (__seed >> 16) & 32767; }

// Куча: блоки подряд, у каждого заголовок из размера и признака "свободен".
char* __hp;
char* __he;
void* malloc(long n) {
    if (!__hp) { __hp = __heap_start(); __he = __heap_end(); long* h = (long*)__hp; h[0] = __he - __hp - 16; h[1] = 1; }
    if (n <= 0) n = 1;
    n = (n + 15) & ~15;
    for (char* p = __hp; p < __he; ) {
        long* h = (long*)p;
        if (h[1] && h[0] >= n) {
            if (h[0] >= n + 32) { long* nx = (long*)(p + 16 + n); nx[0] = h[0] - n - 16; nx[1] = 1; h[0] = n; }
            h[1] = 0;
            return p + 16;
        }
        p = p + 16 + h[0];
    }
    return 0;
}
void free(void* ptr) {
    if (!ptr) return;
    long* h = (long*)((char*)ptr - 16);
    h[1] = 1;
    for (char* p = __hp; p < __he; ) {
        long* a = (long*)p;
        char* q = p + 16 + a[0];
        if (q < __he && a[1] && ((long*)q)[1]) { a[0] = a[0] + 16 + ((long*)q)[0]; continue; }
        p = q;
    }
}
void* calloc(long n, long size) { void* p = malloc(n * size); if (p) memset(p, 0, n * size); return p; }
void* realloc(void* ptr, long n) {
    if (!ptr) return malloc(n);
    long old = ((long*)((char*)ptr - 16))[0];
    if (old >= n) return ptr;
    void* p = malloc(n);
    if (p) { memcpy(p, ptr, old); free(ptr); }
    return p;
}

// Дробное число в текст: prec знаков после запятой, с округлением.
int __fmtf(char* out, double d, int prec) {
    int n = 0;
    if (d != d) { out[0] = 'n'; out[1] = 'a'; out[2] = 'n'; return 3; }
    if (d < 0) { out[n++] = '-'; d = -d; }
    if (d > 9.0e18) { out[n++] = 'i'; out[n++] = 'n'; out[n++] = 'f'; return n; }
    double scale = 1;
    for (int i = 0; i < prec; i++) scale = scale * 10;
    double r = d + 0.5 / scale;
    unsigned long ip = (long)r;
    unsigned long fp = (long)((r - (double)ip) * scale);
    char t[24]; int q = 0;
    do { t[q++] = '0' + ip % 10; ip = ip / 10; } while (ip);
    while (q) out[n++] = t[--q];
    if (prec > 0) {
        out[n++] = '.';
        for (int i = prec - 1; i >= 0; i--) { t[i] = '0' + fp % 10; fp = fp / 10; }
        for (int i = 0; i < prec; i++) out[n++] = t[i];
    }
    return n;
}

// Форматирование: %d %i %u %x %X %c %s %p %f %%, ширина, точность у %f, 0 и - в начале.
long __vfmt(char* out, long cap, char* f, long* ap) {
    long k = 0;
    char num[24];
    while (*f) {
        if (*f != '%') { if (k < cap - 1) out[k] = *f; k++; f++; continue; }
        f++;
        int left = 0, zero = 0, width = 0;
        if (*f == '-') { left = 1; f++; }
        if (*f == '0') { zero = 1; f++; }
        while (isdigit(*f)) width = width * 10 + (*f++ - '0');
        int prec = 6;
        if (*f == '.') { f++; prec = 0; while (isdigit(*f)) prec = prec * 10 + (*f++ - '0'); if (prec > 15) prec = 15; }
        while (*f == 'l' || *f == 'h' || *f == 'z') f++;
        char c = *f++;
        char* s = num;
        int n = 0;
        if (c == 's') { s = (char*)*ap++; if (!s) s = "(null)"; n = strlen(s); }
        else if (c == 'c') { num[0] = *ap++; n = 1; }
        else if (c == '%') { num[0] = '%'; n = 1; }
        else if (c == 'f' || c == 'g') { double d = *(double*)ap; ap++; n = __fmtf(num, d, prec); }
        else if (c == 'd' || c == 'i' || c == 'u' || c == 'x' || c == 'X' || c == 'p') {
            unsigned long v = *ap++;
            int neg = 0, base = c == 'x' || c == 'X' || c == 'p' ? 16 : 10;
            if ((c == 'd' || c == 'i') && (long)v < 0) { neg = 1; v = -(long)v; }
            char* dig = c == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            char t[24]; int q = 0;
            do { t[q++] = dig[v % base]; v = v / base; } while (v);
            if (neg) num[n++] = '-';
            if (c == 'p') { num[n++] = '0'; num[n++] = 'x'; }
            while (q) num[n++] = t[--q];
        } else { num[0] = c; n = 1; }
        int pad = width > n ? width - n : 0;
        if (!left) for (int i = 0; i < pad; i++) { if (k < cap - 1) out[k] = zero ? '0' : ' '; k++; }
        for (int i = 0; i < n; i++) { if (k < cap - 1) out[k] = s[i]; k++; }
        if (left) for (int i = 0; i < pad; i++) { if (k < cap - 1) out[k] = ' '; k++; }
    }
    if (cap > 0) out[k < cap - 1 ? k : cap - 1] = 0;
    return k;
}
// Математика. Корень - одна инструкция процессора, остальное рядами.
#define M_PI 3.14159265358979323846
#define M_E 2.7182818284590452354
double sqrt(double x) { return __sqrt(x); }
double fabs(double x) { return x < 0 ? -x : x; }
double floor(double x) { double d = (double)(long)x; return d > x ? d - 1 : d; }
double ceil(double x) { double f = floor(x); return f < x ? f + 1 : f; }
double round(double x) { return x < 0 ? -floor(-x + 0.5) : floor(x + 0.5); }
double fmod(double a, double b) { return a - b * (double)(long)(a / b); }
double sin(double x) {
    x = x - 2 * M_PI * floor((x + M_PI) / (2 * M_PI));
    double term = x, sum = x;
    for (int i = 1; i < 12; i++) { term = -term * x * x / ((2 * i) * (2 * i + 1)); sum = sum + term; }
    return sum;
}
double cos(double x) { return sin(x + M_PI / 2); }
double tan(double x) { return sin(x) / cos(x); }
double exp(double x) {
    long k = (long)round(x / 0.69314718055994530942);
    double r = x - k * 0.69314718055994530942, term = 1, sum = 1;
    for (int i = 1; i < 20; i++) { term = term * r / i; sum = sum + term; }
    while (k > 0) { sum = sum * 2; k--; }
    while (k < 0) { sum = sum / 2; k++; }
    return sum;
}
double log(double x) {
    if (x <= 0) return -1.0e308;
    long k = 0;
    while (x > 2) { x = x / 2; k++; }
    while (x < 1) { x = x * 2; k--; }
    double y = (x - 1) / (x + 1), y2 = y * y, term = y, sum = 0;
    for (int i = 1; i < 60; i = i + 2) { sum = sum + term / i; term = term * y2; }
    return 2 * sum + k * 0.69314718055994530942;
}
double pow(double a, double b) {
    long n = (long)b;
    if ((double)n == b && n > -64 && n < 64) {
        double r = 1; int neg = n < 0; if (neg) n = -n;
        while (n) { if (n & 1) r = r * a; a = a * a; n = n >> 1; }
        return neg ? 1 / r : r;
    }
    return exp(b * log(a));
}
double atan(double x) {
    if (x < 0) return -atan(-x);
    if (x > 1) return M_PI / 2 - atan(1 / x);
    // Два раза делим угол пополам, чтобы ряд сходился быстро.
    x = x / (1 + sqrt(1 + x * x));
    x = x / (1 + sqrt(1 + x * x));
    double x2 = x * x, term = x, sum = 0;
    for (int i = 1; i < 40; i = i + 2) { sum = sum + term / i; term = -term * x2; }
    return 4 * sum;
}
double atan2(double y, double x) {
    if (x > 0) return atan(y / x);
    if (x < 0) return y >= 0 ? atan(y / x) + M_PI : atan(y / x) - M_PI;
    return y > 0 ? M_PI / 2 : y < 0 ? -M_PI / 2 : 0;
}
double atof(char* s) {
    double r = 0, f = 1; int neg = 0;
    while (*s == ' ') s++;
    if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    while (isdigit(*s)) { r = r * 10 + (*s - '0'); s++; }
    if (*s == '.') { s++; while (isdigit(*s)) { f = f / 10; r = r + (*s - '0') * f; s++; } }
    return neg ? -r : r;
}

char __pbuf[2048];
int print(char* s) { return __syscall(1, s, strlen(s), 0, 0, 0); }
int puts(char* s) { print(s); return print("\n"); }
int putchar(int c) { char b[2]; b[0] = c; b[1] = 0; __syscall(1, b, 1, 0, 0, 0); return c; }
int printf(char* fmt, ...) { long n = __vfmt(__pbuf, 2048, fmt, __va_start()); print(__pbuf); return n; }
int sprintf(char* out, char* fmt, ...) { return __vfmt(out, 1 << 30, fmt, __va_start()); }
int snprintf(char* out, long cap, char* fmt, ...) { return __vfmt(out, cap, fmt, __va_start()); }
char* itoa(long v, char* out) { sprintf(out, "%d", v); return out; }

// Окно программы, события, время.
void clear(unsigned color) { __syscall(11, color, 0, 0, 0, 0); }
void rect(int x, int y, int w, int h, unsigned color) { __syscall(12, x, y, w, h, color); }
void text(int x, int y, char* s, unsigned color) { __syscall(13, x, y, s, color, 0); }
void pixel(int x, int y, unsigned color) { __syscall(14, x, y, color, 0, 0); }
void flush() { __syscall(15, 0, 0, 0, 0, 0); }
void wait() { __syscall(21, 0, 0, 0, 0, 0); }
int poll(yv_event* e) { return __syscall(20, e, 0, 0, 0, 0); }
long ticks_ms() { return __syscall(22, 0, 0, 0, 0, 0); }
void sleep_ms(long ms) { __syscall(23, ms, 0, 0, 0, 0); }
void line(int x0, int y0, int x1, int y1, unsigned color) {
    int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (;;) {
        pixel(x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}
void circle(int cx, int cy, int r, unsigned color) {
    for (int y = -r; y <= r; y++) for (int x = -r; x <= r; x++) if (x * x + y * y <= r * r) pixel(cx + x, cy + y, color);
}

// Окно любого размера. Холст сначала 640x400; canvas_size меняет его (до 3840x2160),
// окно подстраивается само. Когда человек тянет окно, приходит событие YV_EV_RESIZE с
// новым размером в x и y: можно взять такой же холст и рисовать без растяжения.
#define YV_EV_RESIZE 5
int __cw = 640, __ch = 400;
int canvas_size(int w, int h) { int ok = __syscall(16, w, h, 0, 0, 0) == 0; if (ok) { __cw = w; __ch = h; } return ok; }
int canvas_w() { return __cw; }
int canvas_h() { return __ch; }
void window_title(char* t) { __syscall(17, t, strlen(t), 0, 0, 0); }
int window_w() { return (int)(__syscall(18, 0, 0, 0, 0, 0) >> 32); }
int window_h() { return (int)(__syscall(18, 0, 0, 0, 0, 0) & 0xFFFFFFFF); }

// Сеть: HTTP и HTTPS. Ответ ложится в buf (с нулём на конце, если влез), возвращается его
// длина. Ошибка - число меньше нуля: -1 нет сети или адреса, -404 и другие - код сервера.
long http_get(char* url, char* buf, long cap) { return __syscall(40, url, buf, cap, 0, 0); }
long http_post(char* url, char* json, char* buf, long cap) { return __syscall(40, url, buf, cap, json, strlen(json)); }

long fs_write(char* name, void* data, long len) { return __syscall(30, name, strlen(name), data, len, 0); }
long fs_read(char* name, void* buf, long cap) { return __syscall(31, name, strlen(name), buf, cap, 0); }

int yv_up(unsigned c) { return c == 'w' || c == 'W' || c == 0x446 || c == 0x426; }
int yv_down(unsigned c) { return c == 's' || c == 'S' || c == 0x44B || c == 0x42B; }
int yv_left(unsigned c) { return c == 'a' || c == 'A' || c == 0x444 || c == 0x424; }
int yv_right(unsigned c) { return c == 'd' || c == 'D' || c == 0x432 || c == 0x412; }

void yv_exit() { exit(0); }
void yv_print(char* s, long n) { __syscall(1, s, n, 0, 0, 0); }
void yv_clear(unsigned c) { clear(c); }
void yv_rect(int x, int y, int w, int h, unsigned c) { rect(x, y, w, h, c); }
void yv_text(int x, int y, char* s, unsigned c) { text(x, y, s, c); }
void yv_pixel(int x, int y, unsigned c) { pixel(x, y, c); }
void yv_flush() { flush(); }
void yv_wait() { wait(); }
int yv_poll(yv_event* e) { return poll(e); }
long yv_fs_write(char* n, void* d, long l) { return fs_write(n, d, l); }
long yv_fs_read(char* n, void* b, long c) { return fs_read(n, b, c); }
)YC";
}
