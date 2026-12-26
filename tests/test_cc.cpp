// ЫвакCC: программа компилируется, её машинный код запускается прямо здесь, а вывод
// printf и код выхода сверяются с ожидаемыми. Системные вызовы вместо int 0x80 уходят
// функции hostSys.
#include "lang/cc.hpp"
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/mman.h>

namespace yvak::heap {
void* kmalloc(yvak::u64 n) { return malloc(n ? n : 1); }
void kfree(void* p) { free(p); }
}

static jmp_buf g_jb;
static std::string g_out;
static long g_exit = 0;
static int g_draws = 0;
static std::string g_file;

static long hostSys(long n, long a, long b, long c, long d, long) {
    switch (n) {
        case 0: g_exit = a; longjmp(g_jb, 1);
        case 1: g_out.append((const char*)a, (size_t)b); return b;
        case 11: case 12: case 13: case 14: case 15: ++g_draws; return 0;
        case 22: return 1234;
        case 30: g_file.assign((const char*)c, (size_t)d); return d;
        case 31: { size_t k = g_file.size() < (size_t)d ? g_file.size() : (size_t)d; memcpy((void*)c, g_file.data(), k); return (long)k; }
        default: return 0;
    }
}

static std::string g_err;
static void onErr(const char* m) { g_err = m; }

static bool run(const char* src, std::string& out, long& code) {
    g_out.clear(); g_err.clear(); g_exit = -999;
    yvak::cc::Options o; o.hostSyscall = (yvak::u64)&hostSys;
    yvak::u8* bin = nullptr; yvak::u64 size = 0;
    if (!yvak::cc::compileEx(src, o, &bin, &size, onErr)) return false;
    void* mem = mmap(nullptr, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    memcpy(mem, bin, size);
    free(bin);
    if (!setjmp(g_jb)) ((void (*)())mem)();
    munmap(mem, size);
    out = g_out; code = g_exit;
    return true;
}

static int fails = 0;
static void expect(const char* name, const char* src, const char* want, long wantCode = 0) {
    std::string out; long code;
    if (getenv("CC_VERBOSE")) { printf("... %s\n", name); fflush(stdout); }
    if (!run(src, out, code)) { printf("ПРОВАЛ %s: не собралось: %s\n", name, g_err.c_str()); ++fails; return; }
    if (out != want || code != wantCode) {
        printf("ПРОВАЛ %s:\n  ждали [%s] код %ld\n  вышло [%s] код %ld\n", name, want, wantCode, out.c_str(), code);
        ++fails;
    }
}
static void expectError(const char* name, const char* src, const char* part) {
    std::string out; long code;
    if (run(src, out, code)) { printf("ПРОВАЛ %s: собралось, а не должно\n", name); ++fails; return; }
    if (!strstr(g_err.c_str(), part)) { printf("ПРОВАЛ %s: ошибка [%s] без [%s]\n", name, g_err.c_str(), part); ++fails; }
}

int main() {
    expect("старый синтаксис", "func add(int a, int b) { return a + b; }\nfunc main() { print(\"x\"); return add(2, 3); }", "x", 5);
    expect("printf", "int main() { printf(\"%d %s %c %x %05d|%-3d|\\n\", -42, \"ок\", 'A', 255, 7, 1); return 0; }",
           "-42 ок A ff 00007|1  |\n");
    expect("циклы", "int main() { int s = 0; for (int i = 1; i <= 10; i++) { if (i == 5) continue; if (i == 9) break; s += i; } "
           "int j = 0; do { j++; } while (j < 3); while (j < 10) j = j * 2; printf(\"%d %d\", s, j); return 0; }", "31 12");
    expect("массивы и указатели", "int a[5] = {5, 3, 9, 1, 7};\n"
           "void sort(int* p, int n) { for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) if (p[j] < p[i]) { int t = p[i]; p[i] = p[j]; p[j] = t; } }\n"
           "int main() { sort(a, 5); int* q = a + 1; printf(\"%d%d%d%d%d %d %d\", a[0], a[1], a[2], a[3], a[4], *q, (int)(&a[4] - q)); return 0; }",
           "13579 3 3");
    expect("структуры", "struct P { char name[8]; int x, y; struct P* next; };\n"
           "int main() { struct P a = {\"ab\", 1, 2, 0}; struct P b; b = a; b.x = 10; struct P* p = &b; p->y += 5; a.next = p;\n"
           "printf(\"%s %d %d %d %d %d\", b.name, a.x, b.x, p->y, a.next->x, (int)sizeof(struct P)); return 0; }",
           "ab 1 10 7 10 24");
    expect("строки и куча", "int main() { char* s = malloc(32); strcpy(s, \"при\"); strcat(s, \"вет\"); char* t = malloc(8); free(t);\n"
           "s = realloc(s, 100); char buf[64]; sprintf(buf, \"[%s:%d]\", s, (int)strlen(s)); puts(buf); free(s); return strcmp(\"a\", \"b\") < 0; }",
           "[привет:12]\n", 1);
    expect("switch", "int f(int v) { switch (v) { case 1: return 10; case 2: case 3: return 20; default: return 30; } }\n"
           "int main() { int r = 0; switch (4) { case 4: r = 1; case 5: r += 2; break; case 6: r = 99; } printf(\"%d %d %d %d\", f(1), f(3), f(7), r); return 0; }",
           "10 20 30 3");
    expect("enum typedef define", "#define N 4\ntypedef enum { RED, GREEN = 5, BLUE } Color;\ntypedef unsigned char byte;\n"
           "int main() { byte b = 300; Color c = BLUE; int arr[N * 2]; printf(\"%d %d %d %d\", b, c, (int)sizeof(arr), N); return 0; }",
           "44 6 32 4");
    expect("операторы", "int main() { int a = 7, b = 3; unsigned u = 0xFFFFFFFF; long l = 1L << 40;\n"
           "printf(\"%d %d %d %d %d %d %d %d %d \", a / b, a % b, -a / b, a & b, a | b, a ^ b, ~a, a << 2, -16 >> 2);\n"
           "printf(\"%u %d %d %d %d\", u, l > 0, !a, a > b ? a : b, (a, b)); return 0; }",
           "2 1 -2 3 7 4 -8 28 -4 4294967295 1 0 7 3");
    expect("рекурсия и глобальные", "int calls; int fib(int n) { calls++; return n < 2 ? n : fib(n - 1) + fib(n - 2); }\n"
           "char* names[] = {\"ноль\", \"один\"}; int main() { printf(\"%d %d %s\", fib(15), calls, names[1]); return 0; }",
           "610 1973 один");
    expect("char и ++", "int main() { char s[] = \"abc\"; char* p = s; *p++ = 'X'; ++*p; int n = 0; while (s[n]) n++; "
           "unsigned char c = 255; c++; printf(\"%s %d %d %d\", s, n, c, (int)sizeof(s)); return 0; }", "Xcc 3 0 4");
    expect("вызов до описания", "int main() { return later(4); }\nint later(int x) { return x * 3; }", "", 12);
    expect("файлы и графика", "int main() { fs_write(\"f\", \"данные\", 12); char b[32]; long n = fs_read(\"f\", b, 31); b[n] = 0;\n"
           "clear(0); rect(1, 2, 3, 4, 5); flush(); printf(\"%s %d\", b, (int)ticks_ms()); return 0; }", "данные 1234");
    expect("своя функция вместо библиотечной", "int strlen(char* s) { return 99; }\nint main() { return strlen(\"a\"); }", "", 99);
    expect("void-функция и выход", "void hi() { printf(\"hi\"); exit(7); }\nint main() { hi(); return 1; }", "hi", 7);

    expect("восемь параметров", "long f(long a, long b, long c, long d, long e, long g, long h, long i) { return a + b * 2 + c * 3 + d * 4 + e * 5 + g * 6 + h * 7 + i * 8; }\n"
           "int main() { printf(\"%d %d %d %d %d %d %d %d %d\", 1, 2, 3, 4, 5, 6, 7, 8, (int)f(1, 1, 1, 1, 1, 1, 1, 2)); return 0; }",
           "1 2 3 4 5 6 7 8 44");

    expect("пример из руководства", R"X(#define N 5
typedef struct { char name[16]; int score; } Player;
Player top[N] = { {"Ывак", 90}, {"Аня", 75}, {"Боря", 82}, {"Вера", 99}, {"Гоша", 60} };
int main() {
    for (int i = 0; i < N; i++)
        for (int j = i + 1; j < N; j++)
            if (top[j].score > top[i].score) { Player t = top[i]; top[i] = top[j]; top[j] = t; }
    for (int i = 0; i < N; i++) printf("%d. %-6s %3d\n", i + 1, top[i].name, top[i].score);
    return 0;
})X", "1. Вера  99\n2. Ывак  90\n3. Боря  82\n4. Аня  75\n5. Гоша  60\n");

    expect("указатели на функции", R"X(int add(int a, int b) { return a + b; }
int mul(int a, int b) { return a * b; }
typedef int (*Op)(int, int);
struct Btn { char* name; Op fn; };
int apply(int (*f)(int, int), int x, int y) { return f(x, y); }
long sum8(long a, long b, long c, long d, long e, long f, long g, long h) { return a + b + c + d + e + f + g + 10 * h; }
int main() {
    int (*ops[2])(int, int) = { add, mul };
    Op p = &mul;
    struct Btn b = { "плюс", add };
    long (*s)(long, long, long, long, long, long, long, long) = sum8;
    printf("%d %d %d %d %d %d %d", ops[0](2, 3), ops[1](2, 3), p(4, 5), (*p)(6, 7), apply(add, 10, 20), b.fn(1, 1), (int)s(1, 1, 1, 1, 1, 1, 1, 2));
    return p == mul ? 0 : 1;
})X", "5 6 20 42 30 2 27");

    expect("дробные числа", R"X(double area(double r) { return M_PI * r * r; }
struct Pt { double x, y; };
int main() {
    double a = 1.5, b = 2;
    int i = 7;
    struct Pt p = { 3.0, 4.0 };
    double d = sqrt(p.x * p.x + p.y * p.y);
    a += 1; a++; a = a * 2 - i / 2;
    double arr[3] = { 0.1, 0.2, 0.3 };
    double s = 0; for (int k = 0; k < 3; k++) s += arr[k];
    printf("%f %.2f %.3f %d %d %.1f %.4f|", a, b / 3, area(1), (int)d, (int)(-2.7), -0.26, s);
    printf("%.4f %.4f %.4f %.4f %.4f %.4f %.4f|", sin(M_PI / 6), cos(0), exp(1), log(M_E * M_E), pow(2, 10), pow(2, 0.5), atan2(1, 1) * 4);
    printf("%d %d %d %d %.0f %.3f", a > b, 1.0e3 == 1000, 0.1 + 0.2 == 0.3, !0.0, floor(-1.5), 2.5e-3);
    return 0;
})X", "4.000000 0.67 3.142 5 -2 -0.3 0.6000|0.5000 1.0000 2.7183 2.0000 1024.0000 1.4142 3.1416|1 1 0 1 -2 0.003");

    expect("структуры по значению", R"X(typedef struct { int x, y; } Vec;
typedef struct { char name[12]; Vec pos; double w; } Thing;
Vec add(Vec a, Vec b) { Vec r; r.x = a.x + b.x; r.y = a.y + b.y; return r; }
Vec make(int x, int y) { Vec v = { x, y }; return v; }
void spoil(Vec v) { v.x = 999; }
Thing grow(Thing t, int k) { t.pos.x += k; t.w = t.w * 2; return t; }
int sum(Vec v) { return v.x + v.y; }
Vec (*op)(Vec, Vec) = add;
int main() {
    Vec a = make(1, 2), b = make(10, 20);
    spoil(a);
    Vec c = add(add(a, b), make(100, 200));
    Vec d = op(make(3, 4), make(5, 6));
    Thing t = { "ывак", { 7, 8 }, 1.5 };
    Thing u = grow(t, 5);
    printf("%d %d|%d %d|%d %d|%d|%s %d %d %.1f|%d %.1f|%d", a.x, a.y, c.x, c.y, d.x, d.y,
           sum(make(40, 2)), u.name, u.pos.x, u.pos.y, u.w, t.pos.x, t.w, make(5, 6).y);
    return 0;
})X", "1 2|111 222|8 10|42|ывак 12 8 3.0|7 1.5|6");

    expectError("неизвестное имя", "int main() { return nope; }", "неизвестное имя");
    expectError("нет main", "int f() { return 1; }", "нет функции main");
    expectError("строка ошибки", "int main() {\n  int x = 1\n  return x;\n}", "строка 3");
    expectError("неописанная функция", "int main() { return missing(1); }", "не описана");

    // Все старые примеры обязаны собираться новым компилятором как есть.
    for (const char* path : { EXAMPLES }) {
        FILE* f = fopen(path, "rb");
        if (!f) { printf("ПРОВАЛ: нет %s\n", path); ++fails; continue; }
        std::string src; char buf[4096]; size_t k;
        while ((k = fread(buf, 1, sizeof buf, f)) > 0) src.append(buf, k);
        fclose(f);
        yvak::u8* bin = nullptr; yvak::u64 size = 0;
        if (!yvak::cc::compile(src.c_str(), &bin, &size, onErr)) { printf("ПРОВАЛ пример %s: %s\n", path, g_err.c_str()); ++fails; }
        free(bin);
    }

    if (!fails) printf("cc: ok\n");
    return fails ? 1 : 0;
}
