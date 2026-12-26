// Тест Python (MicroPython из kernel/third_party/micropython) на хосте: те же исходники и
// порт, что в ядре, а вместо ядра - заглушки ниже (вывод в буфер, ввод из строки, файлы в
// памяти). Проверяет запуск, ошибки со строкой для "Проблем", input, import, open(),
// сборку в .mpy и её запуск, машинный код x86-64 и остановку.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/mman.h>

void yvak_py_init(void *heap, size_t heap_size, void *stack_top, size_t stack_size);
void yvak_py_deinit(void);
void yvak_py_set_path(const char *dir);
void yvak_py_set_argv(const char *name);
void yvak_py_interrupt(void);
int  yvak_py_exec_str(const char *src, size_t len, const char *name, int native);
int  yvak_py_exec_mpy(const unsigned char *data, size_t len, const char *name);
int  yvak_py_check(const char *src, size_t len, const char *name);
int  yvak_py_compile_mpy(const char *src, size_t len, const char *name, const char *out_path, int native);

// --- заглушки ядра ---
static char g_out[1 << 16];
static size_t g_outLen;
void yvak_py_out(const char *s, size_t n) {
    if (g_outLen + n >= sizeof(g_out)) n = sizeof(g_out) - 1 - g_outLen;
    memcpy(g_out + g_outLen, s, n);
    g_outLen += n;
    g_out[g_outLen] = 0;
}

static const char *g_in = "";
int yvak_py_getchar(void) { return *g_in ? (unsigned char)*g_in++ : -1; }

static int g_sleeps, g_stopAfter = -1;
void yvak_py_sleep_ms(unsigned ms) {
    (void)ms;
    if (++g_sleeps == g_stopAfter) yvak_py_interrupt();
}
unsigned long long yvak_py_ticks_us(void) { static unsigned long long t; return t += 10; }
long long yvak_py_unix_time(void) { return 1795000000LL; }
unsigned yvak_py_seed(void) { return 12345; }

#define MAX_FILES 8
static struct { char path[256]; char *data; size_t len; } g_files[MAX_FILES];
static int findFile(const char *p) {
    for (int i = 0; i < MAX_FILES; ++i) if (g_files[i].data && !strcmp(g_files[i].path, p)) return i;
    return -1;
}
// Пути у ядра собираются от папки программы; здесь она "/p".
static void abs_path(const char *p, char *out) {
    if (p[0] == '/') { strcpy(out, p); return; }
    sprintf(out, "/p/%s", p);
}
int yvak_py_file_kind(const char *path) {
    char p[300]; abs_path(path, p);
    if (!strcmp(p, "/p") || !strcmp(p, "/p/")) return 2;
    return findFile(p) >= 0 ? 1 : 0;
}
char *yvak_py_file_load(const char *path, size_t *len) {
    char p[300]; abs_path(path, p);
    int i = findFile(p);
    if (i < 0) return NULL;
    char *b = malloc(g_files[i].len + 1);
    memcpy(b, g_files[i].data, g_files[i].len);
    b[g_files[i].len] = 0;
    *len = g_files[i].len;
    return b;
}
void yvak_py_file_free(char *p) { free(p); }
int yvak_py_file_save(const char *path, const void *data, size_t len) {
    char p[300]; abs_path(path, p);
    int i = findFile(p);
    if (i < 0) for (i = 0; i < MAX_FILES && g_files[i].data; ++i) {}
    if (i >= MAX_FILES) return 0;
    free(g_files[i].data);
    strcpy(g_files[i].path, p);
    g_files[i].data = malloc(len + 1);
    memcpy(g_files[i].data, data, len);
    g_files[i].len = len;
    return 1;
}
void *yvak_py_exec_arena(size_t *size) {
    static void *a;
    if (!a) a = mmap(NULL, 4 << 20, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    *size = 4 << 20;
    return a;
}
void yvak_py_fatal(const char *why) { fprintf(stderr, "FATAL: %s\n", why); abort(); }

int  yvak_py_win_open(int w, int h, const char *t) { (void)w; (void)h; (void)t; return 1; }
void yvak_py_win_clear(unsigned c) { (void)c; }
void yvak_py_win_rect(int x, int y, int w, int h, unsigned c) { (void)x; (void)y; (void)w; (void)h; (void)c; }
void yvak_py_win_pixel(int x, int y, unsigned c) { (void)x; (void)y; (void)c; }
void yvak_py_win_line(int a, int b, int c, int d, unsigned e) { (void)a; (void)b; (void)c; (void)d; (void)e; }
void yvak_py_win_circle(int x, int y, int r, unsigned c, int f) { (void)x; (void)y; (void)r; (void)c; (void)f; }
void yvak_py_win_text(int x, int y, const char *s, unsigned c, int z) { (void)x; (void)y; (void)s; (void)c; (void)z; }
int  yvak_py_win_show(void) { return 1; }
int  yvak_py_win_poll(int *k, int *a, int *b) { (void)k; (void)a; (void)b; return 0; }
void yvak_py_win_size(int *w, int *h) { *w = 640; *h = 480; }
int  yvak_py_win_mouse(int *x, int *y) { *x = *y = 0; return 0; }
void yvak_py_notify(const char *t, const char *s) { (void)t; (void)s; }

// Отладка: точки останова и что видно на паузе.
void yvak_py_set_debug(int on);
static int g_bps[8], g_nbps, g_dbgLines[64], g_ndbg, g_dbgCmds[64], g_ncmd;
static char g_lastVars[4096];
int yvak_py_debug_is_break(int line) { for (int i = 0; i < g_nbps; ++i) if (g_bps[i] == line) return 1; return 0; }
int yvak_py_debug_pause(int line, const char *vars) {
    if (g_ndbg < 64) g_dbgLines[g_ndbg] = line;
    snprintf(g_lastVars, sizeof g_lastVars, "%s", vars);
    int c = g_ndbg < g_ncmd ? g_dbgCmds[g_ndbg] : 0;
    ++g_ndbg;
    return c;
}

static void *stopper(void *arg) {
    (void)arg;
    usleep(200 * 1000);
    yvak_py_interrupt();
    return NULL;
}

// --- прогон ---
static char *g_heap;
enum { HEAP = 8 << 20 };

static int run(const char *src, int native) {
    int here;
    g_outLen = 0; g_out[0] = 0;
    yvak_py_init(g_heap, HEAP, &here, 512 * 1024);
    yvak_py_set_path("/p");
    yvak_py_set_argv("main.py");
    int r = yvak_py_exec_str(src, strlen(src), "main.py", native);
    yvak_py_deinit();
    return r;
}

static int has(const char *needle) {
    if (getenv("PYDBG")) fprintf(stderr, "%s", g_out);
    if (!strstr(g_out, needle)) { fprintf(stderr, "нет в выводе: [%s]\nвывод:\n%s\n", needle, g_out); return 0; }
    return 1;
}

int main(void) {
    g_heap = malloc(HEAP);

    // Обычная программа: f-строки, длинные числа, словари, классы, генераторы, кириллица.
    assert(run("print(f'{2**100}')\n"
               "d = {'а': 1, 'б': 2}\n"
               "print(sorted(d.items()))\n"
               "class P:\n"
               "    def __init__(s, x): s.x = x\n"
               "    def __repr__(s): return f'P({s.x})'\n"
               "print([P(i) for i in range(3)])\n"
               "print(sum(x * x for x in range(10)))\n"
               "print('ЫвакОС'.upper(), len('ЫвакОС'), 'ЁЖ Hi'.lower())\n", 0) == 0);
    assert(has("1267650600228229401496703205376\n"));
    assert(has("[('а', 1), ('б', 2)]\n"));
    assert(has("[P(0), P(1), P(2)]\n"));
    assert(has("285\n"));
    assert(has("ЫВАКОС 6 ёж hi\n"));

    // Модули без файлов: json, re, math, random, collections, struct.
    int rr = run("import json, re, math, random, collections, struct, time, heapq\n"
               "print(json.dumps({'a': [1, 2.5]}))\n"
               "print(re.match(r'(\\d+)-(\\d+)', '12-34').group(2))\n"
               "print(math.sqrt(16.0), math.floor(2.7))\n"
               "print(collections.deque([1, 2, 3], 10).popleft())\n"
               "print(struct.pack('<HI', 1, 2))\n"
               "print(round(2.5), round(3.5), round(2.675, 2))\n", 0);
    if (rr) fprintf(stderr, "%s", g_out);
    assert(rr == 0);
    assert(has("{\"a\": [1, 2.5]}\n"));
    assert(has("34\n"));
    assert(has("4.0 2\n"));
    assert(has("1\n"));
    assert(has("b'\\x01\\x00\\x02\\x00\\x00\\x00'\n"));
    assert(strstr(g_out, "2 4 2.67\n") || strstr(g_out, "2 4 2.68\n"));

    // Ошибка во время работы: трассировка и строка для панели "Проблемы".
    assert(run("def f(a):\n    return a + 'x'\n\nf(1)\n", 0) == 1);
    assert(has("Traceback"));
    assert(has("строка 2: TypeError"));

    // Синтаксическая ошибка при проверке (F7).
    g_outLen = 0; g_out[0] = 0;
    {
        int here;
        yvak_py_init(g_heap, HEAP, &here, 512 * 1024);
        const char *bad = "x = 1\nif x\n    pass\n";
        assert(yvak_py_check(bad, strlen(bad), "main.py") == 1);
        const char *good = "x = 1\nif x:\n    pass\n";
        assert(yvak_py_check(good, strlen(good), "main.py") == 0);
        yvak_py_deinit();
    }
    assert(has("строка 2: SyntaxError"));

    // input()
    g_in = "Филипп\n";
    assert(run("n = input('Имя? ')\nprint('Привет,', n)\n", 0) == 0);
    assert(has("Имя? Привет, Филипп\n"));

    // input() без ввода (остановили): программа заканчивается как остановленная.
    g_in = "";
    assert(run("input()\nprint('не дошло')\n", 0) == 2);
    assert(!strstr(g_out, "не дошло"));

    // import модуля из папки программы и open() на запись и чтение.
    yvak_py_file_save("/p/util.py", "def twice(x):\n    return 2 * x\n", 31);
    assert(run("import util\nprint(util.twice(21))\n"
               "with open('out.txt', 'w') as f:\n    f.write('строка 1\\nстрока 2\\n')\n"
               "print(open('out.txt').readlines())\n"
               "for line in open('out.txt'):\n    print(line.strip())\n", 0) == 0);
    assert(has("42\n"));
    assert(has("['строка 1\\n', 'строка 2\\n']\n"));
    assert(has("строка 1\nстрока 2\n"));
    assert(run("open('нет.txt')\n", 0) == 1);
    assert(has("OSError"));

    // Машинный код: декоратор и режим "всё в native".
    const char *prog = "@micropython.native\n"
                       "def fib(n):\n"
                       "    a, b = 0, 1\n"
                       "    for _ in range(n):\n"
                       "        a, b = b, a + b\n"
                       "    return a\n"
                       "print(fib(50))\n";
    assert(run(prog, 0) == 0 && has("12586269025\n"));
    assert(run("def g(n):\n    s = 0\n    for i in range(n):\n        s += i\n    return s\nprint(g(1000))\n", 1) == 0);
    assert(has("499500\n"));

    // Сборка в .mpy (байт-код и машинный код) и запуск готового .mpy.
    for (int native = 0; native < 2; ++native) {
        int here;
        g_outLen = 0;
        yvak_py_init(g_heap, HEAP, &here, 512 * 1024);
        const char *src = "def sq(x):\n    return x * x\nprint('mpy', [sq(i) for i in range(5)])\n";
        assert(yvak_py_compile_mpy(src, strlen(src), "m.py", "/p/m.mpy", native) == 0);
        yvak_py_deinit();
        size_t len = 0;
        char *mpy = yvak_py_file_load("/p/m.mpy", &len);
        assert(mpy && len > 8 && mpy[0] == 'M');
        g_outLen = 0; g_out[0] = 0;
        yvak_py_init(g_heap, HEAP, &here, 512 * 1024);
        int mr = yvak_py_exec_mpy((const unsigned char *)mpy, len, "m.mpy");
        if (mr) fprintf(stderr, "native=%d: %s\n", native, g_out);
        assert(mr == 0);
        yvak_py_deinit();
        assert(has("mpy [0, 1, 4, 9, 16]\n"));
        free(mpy);
    }

    // Стоп: прерывание во время time.sleep - программа останавливается, не падает.
    g_sleeps = 0; g_stopAfter = 5;
    assert(run("import time\nwhile True:\n    time.sleep_ms(1)\n", 0) == 2);
    // И в чистом цикле без sleep: Стоп приходит из другого потока, как в ядре.
    g_stopAfter = -1;
    pthread_t th;
    pthread_create(&th, NULL, stopper, NULL);
    assert(run("i = 0\nwhile True:\n    i += 1\n", 0) == 2);
    pthread_join(th, NULL);

    // sys.exit с кодом 0 - обычное завершение без трассировки.
    assert(run("import sys\nprint('до')\nsys.exit()\n", 0) == 2);
    assert(has("до\n") && !strstr(g_out, "Traceback"));

    // Модуль yvak есть, окно на хосте пустое.
    assert(run("import yvak\nyvak.window(320, 200, 'т')\nyvak.rect(0, 0, 10, 10, (255, 0, 0))\n"
               "yvak.text(1, 1, 'привет')\nyvak.show()\nprint(yvak.size(), yvak.event())\n", 0) == 0);
    assert(has("(640, 480) None\n"));

    // Отладчик: точка на строке 3, потом два шага; переменные видны, функции нет.
    {
        const char *src = "import math\nx = 1\ny = [1, 2, 3]\nx += 10\ndef f():\n    return 5\nz = f()\nprint(x, z)\n";
        g_nbps = 1; g_bps[0] = 3; g_ndbg = 0; g_ncmd = 2; g_dbgCmds[0] = 1; g_dbgCmds[1] = 1;
        yvak_py_set_debug(1);
        assert(run(src, 0) == 0);
        assert(has("11 5\n"));
        assert(g_ndbg == 3 && g_dbgLines[0] == 3 && g_dbgLines[1] == 4 && g_dbgLines[2] == 5);
        // На строке 5 уже есть x = 11 и y, а math и f в список не попадают.
        assert(strstr(g_lastVars, "x = 11\n") && strstr(g_lastVars, "y = [1, 2, 3]\n"));
        assert(!strstr(g_lastVars, "math") && !strstr(g_lastVars, "f ="));
        // Шаг заходит в функцию своего файла.
        g_nbps = 1; g_bps[0] = 7; g_ndbg = 0; g_ncmd = 1; g_dbgCmds[0] = 1;
        assert(run(src, 0) == 0);
        assert(g_ndbg == 2 && g_dbgLines[0] == 7 && g_dbgLines[1] == 6);
        // Стоп с паузы: программа остановлена, как по Ctrl+C.
        g_nbps = 1; g_bps[0] = 2; g_ndbg = 0; g_ncmd = 1; g_dbgCmds[0] = 2;
        assert(run(src, 0) == 2);
        assert(!strstr(g_out, "11 5"));
        // Без отладки точки не мешают.
        yvak_py_set_debug(0);
        g_ndbg = 0;
        assert(run(src, 0) == 0 && g_ndbg == 0);
    }

    free(g_heap);
    printf("python: ok\n");
    return 0;
}
