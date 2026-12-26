// YScript на хосте: программа выполняется целиком, вывод print сверяется с ожидаемым.
// Системная часть (файлы, окно, память) здесь заглушки: проверяется сам язык.
#include "lang/script.hpp"
#include "lang/host.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace yvak::heap {
void* kmalloc(yvak::u64 n) { return malloc(n ? n : 1); }
void kfree(void* p) { free(p); }
}
namespace yvak::host {
void scriptBegin() {}
void scriptEnd() {}
u64 memAlloc(u64) { return 0; }
void memFree(u64) {}
bool memValid(u64, int) { return false; }
u64 memPeek(u64, int) { return 0; }
void memPoke(u64, int, u64) {}
// Два модуля для import: в папке программы и по полному пути.
static const char* const FILES[][2] = {
    { "/proj/mat.ys", "import util\ndef sq(x):\n    return twice(x) * x / 2\n" },
    { "/proj/util.ys", "def twice(x):\n    return x + x\n" },
    { "/lib/hello", "def hello():\n    print(\"привет из модуля\")\n" },
};
int fileOpen(const char* p, int mode) {
    if (mode) return -1;
    for (int i = 0; i < 3; ++i) if (!strcmp(p, FILES[i][0])) return i;
    return -1;
}
int fileRead(int h, char* buf, int cap) {
    int n = (int)strlen(FILES[h][1]); if (n > cap - 1) n = cap - 1;
    memcpy(buf, FILES[h][1], n); buf[n] = 0; return n;
}
bool fileWrite(int, const char*, int) { return false; }
void fileClose(int) {}
u64 ticks() { static u64 t = 0; return ++t; }   // часы идут, иначе sleep ждал бы вечно
u64 hz() { return 1000; }
void sleepMs(u64) {}
bool winOpen(const char*, int, int) { return false; }
void winClear(u32) {}
void winRect(int, int, int, int, u32) {}
void winPixel(int, int, u32) {}
void winLine(int, int, int, int, u32) {}
void winText(int, int, const char*, u32) {}
void winFlush() {}
bool winPoll(int&, int&, int&) { return false; }
i64 rawSyscall(i64, i64, i64, i64, i64) { return 0; }
}

static std::string g_out;
static void out(const char* s) { g_out += s; }
static int fails = 0;

static void expect(const char* name, const char* src, const char* want) {
    g_out.clear();
    yvak::lang::run(src, out);
    if (g_out != want) { printf("ПРОВАЛ %s:\n  ждали [%s]\n  вышло [%s]\n", name, want, g_out.c_str()); ++fails; }
}

int main() {
    // То, что было и раньше: чтобы новое не сломало старое.
    expect("основа", "def f(n):\n    if n <= 1:\n        return 1\n    return n * f(n - 1)\nxs = [1, 2]\nappend(xs, 3)\nprint(f(5), len(xs), xs)\n",
           "120 3 [1, 2, 3]\n");

    // Строки.
    expect("split и join", "p = split(\"a,b,,c\", \",\")\nprint(len(p), p[3])\nprint(join(\"-\", p))\nprint(split(\"  раз  два \"))\n",
           "4 c\na-b--c\n[раз, два]\n");
    expect("find replace", "s = \"мама мыла раму\"\nprint(find(s, \"мыла\"), find(s, \"нет\"))\nprint(replace(s, \"ма\", \"па\"))\n",
           "9 -1\nпапа мыла раму\n");
    expect("регистр и края", "print(upper(\"Привет, ёж!\"), lower(\"ЫВАК OS\"))\nprint(\"[\" + strip(\"  x y \\n\") + \"]\")\n",
           "ПРИВЕТ, ЁЖ! ывак os\n[x y]\n");
    expect("начало и конец", "print(startswith(\"ывак\", \"ыв\"), endswith(\"file.ys\", \".ys\"), startswith(\"a\", \"ab\"))\nprint(substr(\"abcdef\", 2, 3), substr(\"abcdef\", 4))\n",
           "True True False\ncde ef\n");

    // Списки.
    expect("pop insert sort", "xs = [5, 3, 9]\ninsert(xs, 0, 7)\nprint(pop(xs), pop(xs, 0), xs)\nsort(xs)\nprint(xs)\nw = [\"груша\", \"абрикос\", \"вишня\"]\nsort(w)\nprint(w)\n",
           "9 7 [5, 3]\n[3, 5]\n[абрикос, вишня, груша]\n");

    // Словари.
    expect("словарь", "d = dict()\nd[\"кот\"] = 3\nd[\"пёс\"] = 5\nd[\"кот\"] = d[\"кот\"] + 1\nprint(d[\"кот\"], len(d), has(d, \"пёс\"), has(d, \"ёж\"))\nfor k in keys(d):\n    print(k, d[k])\nremove(d, \"кот\")\nprint(d)\n",
           "4 2 True False\nкот 4\nпёс 5\n{пёс: 5}\n");
    expect("числовые ключи", "d = dict()\nd[1] = \"один\"\nd[2] = \"два\"\nprint(d[2], d)\n", "два {1: один, 2: два}\n");
    expect("нет ключа", "d = dict()\nprint(d[\"x\"])\n", "runtime error: key not found\n");
    expect("contains", "print(contains(\"ывакос\", \"ак\"), contains([1, 2], 2), contains([1, 2], 5))\n", "True True False\n");

    // Модули.
    yvak::lang::setBaseDir("/proj");
    expect("import", "import mat\nimport /lib/hello\nprint(sq(7))\nhello()\n", "49\nпривет из модуля\n");
    expect("import нет файла", "import nope\nprint(1)\n", "import: module not found: nope\n");

    // Потоки: обмен через общий список, программа ждёт, пока поток кончится.
    expect("потоки", "def worker(out, n, tag):\n    i = 0\n    while i < n:\n        append(out, tag + str(i))\n        sleep(1)\n        i = i + 1\n"
           "xs = []\na = thread_spawn(\"worker\", xs, 3, \"a\")\nb = thread_spawn(\"worker\", xs, 2, \"b\")\nprint(thread_alive(a), thread_count())\n"
           "while thread_alive(a) or thread_alive(b):\n    sleep(1)\nsort(xs)\nprint(xs, thread_count())\n",
           "True 2\n[a0, a1, a2, b0, b1] 0\n");
    expect("поток переживает main", "def late():\n    sleep(5)\n    print(\"поток последний\")\nthread_spawn(\"late\")\nprint(\"main кончился\")\n",
           "main кончился\nпоток последний\n");
    expect("нет функции", "thread_spawn(\"nope\")\n", "runtime error: thread_spawn: no such function\n");

    if (!fails) printf("script: ok\n");
    return fails ? 1 : 0;
}
