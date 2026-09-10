// ЫвакОС - реализация RAMFS.
#include "ramfs.hpp"
#include "../mem/heap.hpp"
#include "../drivers/blk.hpp"
#include "../lib/string.h"

namespace yvak::fs {

using yvak::u64;

namespace {

Node* g_root = nullptr;

int strcmpz(const char* a, const char* b) {
    while (*a && (*a == *b)) { ++a; ++b; }
    return (u8)*a - (u8)*b;
}

void strcpyz(char* dst, const char* src, u64 max) {
    u64 i = 0;
    for (; src[i] && i < max - 1; ++i) dst[i] = src[i];
    dst[i] = 0;
}

Node* newNode(const char* name, bool isDir, Node* parent) {
    auto* n = static_cast<Node*>(heap::kmalloc(sizeof(Node)));
    if (!n) return nullptr;
    strcpyz(n->name, name, NAME_MAX + 1);
    n->isDir = isDir;
    n->parent = parent;
    n->firstChild = nullptr;
    n->nextSibling = nullptr;
    n->data = nullptr;
    n->size = 0;
    n->cap = 0;
    if (parent) {                       // добавить в список потомков
        n->nextSibling = parent->firstChild;
        parent->firstChild = n;
    }
    return n;
}

} // namespace

Node* root() { return g_root; }

void installSystemFiles();   // определена ниже (идемпотентно дописывает системные файлы)

Node* find(Node* dir, const char* name) {
    if (!dir || !dir->isDir) return nullptr;
    for (Node* c = dir->firstChild; c; c = c->nextSibling)
        if (strcmpz(c->name, name) == 0) return c;
    return nullptr;
}

Node* resolve(const char* path, Node* cwd) {
    Node* cur = (path[0] == '/') ? g_root : (cwd ? cwd : g_root);
    char token[NAME_MAX + 1];
    u64 ti = 0;

    auto step = [&](void) -> bool {
        if (ti == 0) return true;
        token[ti] = 0; ti = 0;
        if (strcmpz(token, ".") == 0) return true;
        if (strcmpz(token, "..") == 0) { if (cur->parent) cur = cur->parent; return true; }
        Node* next = find(cur, token);
        if (!next) { cur = nullptr; return false; }
        cur = next;
        return true;
    };

    for (const char* p = path; *p; ++p) {
        if (*p == '/') { if (!step()) return nullptr; }
        else if (ti < NAME_MAX) token[ti++] = *p;
    }
    if (!step()) return nullptr;
    return cur;
}

Node* mkdir(Node* dir, const char* name) {
    if (!dir || !dir->isDir || find(dir, name)) return nullptr;
    return newNode(name, true, dir);
}

Node* createFile(Node* dir, const char* name) {
    if (!dir || !dir->isDir) return nullptr;
    Node* ex = find(dir, name);
    if (ex) return ex->isDir ? nullptr : ex;
    return newNode(name, false, dir);
}

bool write(Node* file, const char* data, u64 len, bool append) {
    if (!file || file->isDir) return false;
    u64 newSize = append ? file->size + len : len;
    if (newSize > file->cap) {
        u64 cap = newSize + 64;
        char* buf = static_cast<char*>(heap::kmalloc(cap));
        if (!buf) return false;
        if (append && file->data) memcpy(buf, file->data, file->size);
        if (file->data) heap::kfree(file->data);
        file->data = buf;
        file->cap = cap;
    }
    u64 off = append ? file->size : 0;
    memcpy(file->data + off, data, len);
    file->size = newSize;
    return true;
}

bool remove(Node* node) {
    if (!node || node == g_root) return false;
    // Рекурсивно удалить потомков.
    Node* c = node->firstChild;
    while (c) { Node* nx = c->nextSibling; remove(c); c = nx; }
    // Отцепить от родителя.
    Node* p = node->parent;
    if (p) {
        if (p->firstChild == node) p->firstChild = node->nextSibling;
        else for (Node* s = p->firstChild; s; s = s->nextSibling)
                 if (s->nextSibling == node) { s->nextSibling = node->nextSibling; break; }
    }
    if (node->data) heap::kfree(node->data);
    heap::kfree(node);
    return true;
}

void pathOf(Node* node, char* buf, u64 bufSize) {
    if (!node || node == g_root) { strcpyz(buf, "/", bufSize); return; }
    // Собрать путь, проходя к корню (через стек имён).
    const char* parts[32];
    int n = 0;
    for (Node* c = node; c && c != g_root && n < 32; c = c->parent) parts[n++] = c->name;
    u64 pos = 0;
    if (n == 0) { strcpyz(buf, "/", bufSize); return; }
    for (int i = n - 1; i >= 0; --i) {
        if (pos < bufSize - 1) buf[pos++] = '/';
        for (const char* s = parts[i]; *s && pos < bufSize - 1; ++s) buf[pos++] = *s;
    }
    buf[pos] = 0;
}

// ---- Постоянное хранилище ----
namespace {

constexpr u64 MAX_DATA = 1024 * 1024;    // 1 МиБ образа ФС (буфер в ОЗУ)

u8* g_buf = nullptr;
u64 g_pos = 0, g_cap = 0;
bool g_fail = false;

// Границы примонтированного раздела YVAK (LBA). Суперблок - в g_baseLba,
// данные - начиная с g_baseLba+1. Пока не смонтировано - работаем от 0.
u64  g_baseLba = 0;
u64  g_partSectors = 0;   // сколько секторов доступно в разделе (0 = не ограничено)
bool g_mounted = false;

void putB(u8 v)   { if (g_pos < g_cap) g_buf[g_pos] = v; else g_fail = true; ++g_pos; }
u8   getB()       { return (g_pos < g_cap) ? g_buf[g_pos++] : (g_fail = true, (u8)0); }
void putU32(u32 v){ putB(v); putB(v >> 8); putB(v >> 16); putB(v >> 24); }
u32  getU32()     { u32 v = getB(); v |= (u32)getB() << 8; v |= (u32)getB() << 16; v |= (u32)getB() << 24; return v; }

void putName(const char* n) {
    u8 l = 0; while (n[l]) ++l;
    putB(l);
    for (u8 i = 0; i < l; ++i) putB(n[i]);
}

void serDir(Node* dir) {
    for (Node* c = dir->firstChild; c; c = c->nextSibling) {
        if (c->isDir) { putB(2); putName(c->name); serDir(c); }
        else if (c->size > 100000) {
            // Крупные файлы (картинки/фото/обои) НЕ сохраняем - они грузятся
            // модулями Limine при каждой загрузке (иначе переполнят образ ФС).
        } else {
            putB(1); putName(c->name); putU32((u32)c->size);
            for (u64 i = 0; i < c->size; ++i) putB((u8)c->data[i]);
        }
    }
    putB(0);   // конец списка потомков
}

void deserDir(Node* parent) {
    for (;;) {
        u8 t = getB();
        if (g_fail || t == 0) return;
        u8 l = getB();
        char name[NAME_MAX + 1];
        if (l > NAME_MAX) l = NAME_MAX;
        for (u8 i = 0; i < l; ++i) name[i] = (char)getB();
        name[l] = 0;
        if (t == 2) {
            Node* d = mkdir(parent, name);
            if (d) deserDir(d); else return;
        } else if (t == 1) {
            u32 sz = getU32();
            Node* f = createFile(parent, name);
            if (g_pos + sz <= g_cap && f) write(f, reinterpret_cast<char*>(g_buf + g_pos), sz, false);
            g_pos += sz;
        } else return;
    }
}

} // namespace

bool diskPresent() { return blk::present(); }

bool saveToDisk() {
    if (!blk::present()) return false;
    if (!g_mounted) return false;   // без раздела YVAK писать некуда (не трогаем LBA 0)
    // Пишем только внутрь собственного раздела YVAK (g_baseLba), поэтому старой
    // защиты "чужого диска" больше не нужно - за границы ESP/загрузчика не лезем.

    u8* buf = static_cast<u8*>(heap::kmalloc(MAX_DATA + 512));
    if (!buf) return false;
    g_buf = buf; g_pos = 0; g_cap = MAX_DATA; g_fail = false;
    serDir(g_root);
    if (g_fail) { heap::kfree(buf); return false; }   // не влезло
    u64 len = g_pos;

    u64 sectors = (len + 511) / 512;
    // Не выходим за пределы раздела (суперблок + данные).
    if (g_partSectors && (1 + sectors) > g_partSectors) { heap::kfree(buf); return false; }

    u8 sb[512];
    for (int i = 0; i < 512; ++i) sb[i] = 0;
    sb[0] = 'Y'; sb[1] = 'V'; sb[2] = 'K'; sb[3] = 'F';
    sb[8] = len & 0xFF; sb[9] = (len >> 8) & 0xFF; sb[10] = (len >> 16) & 0xFF; sb[11] = (len >> 24) & 0xFF;
    if (!blk::write((u32)g_baseLba, sb)) { heap::kfree(buf); return false; }

    for (u64 j = len; j < sectors * 512; ++j) buf[j] = 0;   // добить хвост последнего сектора
    bool ok = blk::writeMulti((u32)(g_baseLba + 1), buf, (u32)sectors);
    heap::kfree(buf);
    return ok;
}

bool loadFromDisk() {
    if (!blk::present()) return false;
    u8 sb[512];
    if (!blk::read((u32)g_baseLba, sb)) return false;
    if (sb[0] != 'Y' || sb[1] != 'V' || sb[2] != 'K' || sb[3] != 'F') return false;
    u32 len = sb[8] | ((u32)sb[9] << 8) | ((u32)sb[10] << 16) | ((u32)sb[11] << 24);
    if (len == 0 || len > MAX_DATA) return false;

    u8* buf = static_cast<u8*>(heap::kmalloc(MAX_DATA + 512));
    if (!buf) return false;
    u64 sectors = (len + 511) / 512;
    blk::readMulti((u32)(g_baseLba + 1), buf, (u32)sectors);

    // Очистить текущее дерево.
    Node* c = g_root->firstChild;
    while (c) { Node* nx = c->nextSibling; remove(c); c = nx; }

    g_buf = buf; g_pos = 0; g_cap = len; g_fail = false;
    deserDir(g_root);
    heap::kfree(buf);
    installSystemFiles();   // обновление ОС приносит новые системные файлы
    return true;
}

bool mounted() { return g_mounted; }

bool mount(u64 firstLba, u64 lastLba) {
    if (lastLba < firstLba) return false;
    g_baseLba = firstLba;
    g_partSectors = (lastLba - firstLba) + 1;
    g_mounted = true;
    return loadFromDisk();     // false - на разделе ещё нет YVKF (нужен format)
}

bool format(u64 firstLba, u64 lastLba) {
    if (lastLba < firstLba) return false;
    g_baseLba = firstLba;
    g_partSectors = (lastLba - firstLba) + 1;
    g_mounted = true;
    return saveToDisk();       // записать текущее (дефолтное) дерево на раздел
}

bool sync() { return g_mounted ? saveToDisk() : false; }

void init() {
    g_root = newNode("", true, nullptr);

    mkdir(g_root, "bin");
    Node* etc = mkdir(g_root, "etc");
    mkdir(g_root, "home");
    mkdir(etc, ".ы");     // скрытый служебный каталог (для "взвода" скрытого скрипта)

    Node* ver = createFile(etc, "version");
    const char* v = "ЫвакОС 0.4\nЫвак Inc.\n";
    write(ver, v, strlen(v), false);

    installSystemFiles();
}

// Дописать системные файлы (readme, демо, руководство), если их ещё нет.
// Вызывается и при первом старте, и после загрузки ФС с диска - чтобы обновление
// загрузчика приносило новые системные файлы, не затирая пользовательские данные.
void installSystemFiles() {
    if (!find(g_root, "readme.txt")) {
    Node* readme = createFile(g_root, "readme.txt");
    const char* r =
        "Добро пожаловать в ЫвакОС!\n"
        "Файлы хранятся на разделе YVAK флешки (сохранение: save).\n"
        "Команды: help, ls, cd, cat, mkdir, touch, write, rm, echo.\n"
        "Язык YScript: check/build/run <file.ys>. Пример: run /hello.ys\n"
        "Язык ЫвакCC (подмножество Си): открой .c-файл в ЫвакIDE (иде <file.c>).\n"
        "Справочник по языку: cat /GUIDE.txt, cat /docs-yvakcc.txt\n"
        "Слава труду!\n";
    write(readme, r, strlen(r), false);
    }

    // Демонстрационная программа на языке YScript (Python-подобный).
    if (!find(g_root, "hello.ys")) {
    Node* demo = createFile(g_root, "hello.ys");
    const char* d =
        "# First program in YScript (run:  run /hello.ys)\n"
        "\n"
        "def factorial(n):\n"
        "    if n <= 1:\n"
        "        return 1\n"
        "    return n * factorial(n - 1)\n"
        "\n"
        "print(\"Hello from YScript!\")\n"
        "\n"
        "# a loop\n"
        "i = 0\n"
        "while i < 5:\n"
        "    print(\"tick\", i)\n"
        "    i = i + 1\n"
        "\n"
        "# a list and a for-loop\n"
        "nums = [10, 20, 30]\n"
        "total = 0\n"
        "for x in nums:\n"
        "    total = total + x\n"
        "print(\"sum =\", total)\n"
        "\n"
        "print(\"5! =\", factorial(5))\n"
        "print(\"pi ~\", 3.14)\n"
        "print(\"bitwise:\", 0xF0 | 0x0F)\n";
    write(demo, d, strlen(d), false);
    }

    // Графическое демо: открывает окно и рисует.
    if (!find(g_root, "graphics.ys")) {
    Node* gfx = createFile(g_root, "graphics.ys");
    const char* g =
        "# Graphics demo (run:  run /graphics.ys)\n"
        "window(\"YScript Graphics\", 400, 300)\n"
        "gfx_clear(0x101828)\n"
        "\n"
        "# a row of rectangles\n"
        "x = 20\n"
        "while x < 380:\n"
        "    gfx_rect(x, 40, 30, 30, rgb(x % 255, 120, 200))\n"
        "    x = x + 40\n"
        "\n"
        "gfx_line(20, 100, 380, 260, 0xFFCC00)\n"
        "gfx_text(20, 130, \"Hello from YScript graphics!\", 0xFFFFFF)\n"
        "\n"
        "# memory (pointers): store and read back a value\n"
        "p = alloc(16)\n"
        "poke32(p, 12345)\n"
        "gfx_text(20, 160, \"peek32 = \" + peek32(p), 0x9FE0A0)\n"
        "free(p)\n"
        "\n"
        "gfx_flush()\n"
        "print(\"drew a window; click its taskbar button to view\")\n";
    write(gfx, g, strlen(g), false);
    }

    // Демо структур.
    if (!find(g_root, "structs.ys")) {
    Node* st = createFile(g_root, "structs.ys");
    const char* s =
        "# Structs demo\n"
        "struct Point:\n"
        "    x\n"
        "    y\n"
        "\n"
        "struct Rect:\n"
        "    pos\n"
        "    w\n"
        "    h\n"
        "\n"
        "def area(r):\n"
        "    return r.w * r.h\n"
        "\n"
        "p = Point(10, 20)\n"
        "print(\"point:\", p, \"x=\", p.x)\n"
        "p.x = 99\n"
        "print(\"after p.x = 99:\", p.x)\n"
        "\n"
        "r = Rect(Point(0, 0), 40, 5)\n"
        "print(\"rect:\", r)\n"
        "print(\"area:\", area(r))\n"
        "print(\"nested field r.pos.x =\", r.pos.x)\n";
    write(st, s, strlen(s), false);
    }

    // Анимация: движущийся квадрат (окно живёт, sleep не морозит UI).
    if (!find(g_root, "animate.ys")) {
    Node* an = createFile(g_root, "animate.ys");
    const char* a =
        "# Animation demo - press Esc to stop (run:  run /animate.ys)\n"
        "window(\"Bouncing box\", 400, 300)\n"
        "x = 0\n"
        "dx = 4\n"
        "while True:\n"
        "    gfx_clear(0x101828)\n"
        "    gfx_rect(x, 130, 40, 40, rgb(80, 200, 160))\n"
        "    gfx_text(10, 10, \"press Esc to stop\", 0x88AACC)\n"
        "    gfx_flush()\n"
        "    x = x + dx\n"
        "    if x > 360:\n"
        "        dx = -4\n"
        "    if x < 0:\n"
        "        dx = 4\n"
        "    sleep(16)\n";
    write(an, a, strlen(a), false);
    }

    // Интерактивный ввод.
    if (!find(g_root, "ask.ys")) {
    Node* ak = createFile(g_root, "ask.ys");
    const char* a =
        "# Interactive input demo (run from terminal:  run /ask.ys)\n"
        "name = input(\"What is your name? \")\n"
        "print(\"Hello,\", name)\n"
        "print(\"Your name has\", len(name), \"characters.\")\n";
    write(ak, a, strlen(a), false);
    }

    // Файловое демо: пишет и читает файл.
    if (!find(g_root, "files.ys")) {
    Node* fl = createFile(g_root, "files.ys");
    const char* fdemo =
        "# File I/O demo\n"
        "write_file(\"/tmp_note.txt\", \"saved by YScript\\n\")\n"
        "text = read_file(\"/tmp_note.txt\")\n"
        "print(\"file says:\", text)\n"
        "print(\"uptime seconds:\", uptime())\n";
    write(fl, fdemo, strlen(fdemo), false);
    }

    // Игра 1: Змейка (интерактивная, WASD/стрелки).
    if (!find(g_root, "snake.ys")) {
    Node* sn = createFile(g_root, "snake.ys");
    const char* s =
        "# Snake game - WASD or arrows, eat yellow food, avoid walls and yourself.\n"
        "# Run:  run /snake.ys   (Esc to quit)\n"
        "window(\"Snake\", 400, 300)\n"
        "W = 20\n"
        "H = 15\n"
        "C = 20\n"
        "sx = [5]\n"
        "sy = [7]\n"
        "dx = 1\n"
        "dy = 0\n"
        "fx = 12\n"
        "fy = 7\n"
        "score = 0\n"
        "seed = ticks() + 7\n"
        "alive = True\n"
        "while alive:\n"
        "    ev = poll_event()\n"
        "    while ev != None:\n"
        "        k = ev[1]\n"
        "        if (k == 119 or k == 57346) and dy == 0:\n"
        "            dx = 0\n"
        "            dy = -1\n"
        "        if (k == 115 or k == 57347) and dy == 0:\n"
        "            dx = 0\n"
        "            dy = 1\n"
        "        if (k == 97 or k == 57344) and dx == 0:\n"
        "            dx = -1\n"
        "            dy = 0\n"
        "        if (k == 100 or k == 57345) and dx == 0:\n"
        "            dx = 1\n"
        "            dy = 0\n"
        "        ev = poll_event()\n"
        "    nx = sx[0] + dx\n"
        "    ny = sy[0] + dy\n"
        "    if nx < 0 or nx >= W or ny < 0 or ny >= H:\n"
        "        alive = False\n"
        "    n = len(sx)\n"
        "    i = 0\n"
        "    while i < n:\n"
        "        if sx[i] == nx and sy[i] == ny:\n"
        "            alive = False\n"
        "        i = i + 1\n"
        "    if alive:\n"
        "        grew = nx == fx and ny == fy\n"
        "        if grew:\n"
        "            append(sx, sx[n-1])\n"
        "            append(sy, sy[n-1])\n"
        "            n = n + 1\n"
        "        i = n - 1\n"
        "        while i > 0:\n"
        "            sx[i] = sx[i-1]\n"
        "            sy[i] = sy[i-1]\n"
        "            i = i - 1\n"
        "        sx[0] = nx\n"
        "        sy[0] = ny\n"
        "        if grew:\n"
        "            score = score + 1\n"
        "            seed = seed * 1103515245 + 12345\n"
        "            fx = abs(seed) % W\n"
        "            seed = seed * 1103515245 + 12345\n"
        "            fy = abs(seed) % H\n"
        "        gfx_clear(0x101828)\n"
        "        gfx_rect(fx*C, fy*C, C-2, C-2, 0xF0C000)\n"
        "        i = 0\n"
        "        while i < n:\n"
        "            col = 0x40D080\n"
        "            if i == 0:\n"
        "                col = 0x90FFC0\n"
        "            gfx_rect(sx[i]*C, sy[i]*C, C-2, C-2, col)\n"
        "            i = i + 1\n"
        "        gfx_text(6, 6, \"score \" + score, 0xFFFFFF)\n"
        "        gfx_flush()\n"
        "        sleep(120)\n"
        "gfx_clear(0x201014)\n"
        "gfx_text(150, 130, \"GAME OVER\", 0xFF6060)\n"
        "gfx_text(150, 155, \"score \" + score, 0xFFFFFF)\n"
        "gfx_flush()\n";
    write(sn, s, strlen(s), false);
    }

    // Игра 2: Лови падающие предметы (A/D - двигать корзину).
    if (!find(g_root, "catch.ys")) {
    Node* ct = createFile(g_root, "catch.ys");
    const char* s =
        "# Catch game - A/D or arrows move the basket, catch yellow items.\n"
        "# Run:  run /catch.ys   (Esc to quit)\n"
        "window(\"Catch\", 400, 300)\n"
        "px = 170\n"
        "score = 0\n"
        "lives = 3\n"
        "ix = 100\n"
        "iy = 0\n"
        "seed = ticks() + 3\n"
        "while lives > 0:\n"
        "    ev = poll_event()\n"
        "    while ev != None:\n"
        "        k = ev[1]\n"
        "        if k == 97 or k == 57344:\n"
        "            px = px - 26\n"
        "        if k == 100 or k == 57345:\n"
        "            px = px + 26\n"
        "        ev = poll_event()\n"
        "    if px < 0:\n"
        "        px = 0\n"
        "    if px > 340:\n"
        "        px = 340\n"
        "    iy = iy + 9\n"
        "    if iy > 262:\n"
        "        if ix + 16 > px and ix < px + 60:\n"
        "            score = score + 1\n"
        "        else:\n"
        "            lives = lives - 1\n"
        "        iy = 0\n"
        "        seed = seed * 1103515245 + 12345\n"
        "        ix = abs(seed) % 372\n"
        "    gfx_clear(0x101828)\n"
        "    gfx_rect(ix, iy, 16, 16, 0xF0C000)\n"
        "    gfx_rect(px, 274, 60, 12, 0x60A0F0)\n"
        "    gfx_text(6, 6, \"score \" + score + \"   lives \" + lives, 0xFFFFFF)\n"
        "    gfx_flush()\n"
        "    sleep(33)\n"
        "gfx_clear(0x201014)\n"
        "gfx_text(120, 130, \"GAME OVER  score \" + score, 0xFF8080)\n"
        "gfx_flush()\n";
    write(ct, s, strlen(s), false);
    }

    // ЫвакCC demo: window graphics with a C-subset compiler (open in ЫвакIDE, Проверить/Запустить).
    if (!find(g_root, "hello.c")) {
    Node* hc = createFile(g_root, "hello.c");
    const char* hcSrc =
        "// First program in ЫвакCC (open in ЫвакIDE, toggle language to Си, press Запустить)\n"
        "func main() {\n"
        "    clear(0x14171C);\n"
        "    rect(20, 20, 600, 360, 0x1F2530);\n"
        "    text(40, 40, \"Hello from YvakCC!\", 0xFFD35C);\n"
        "    text(40, 70, \"A tiny C-subset compiler that runs inside the kernel.\", 0xC8D0DC);\n"
        "\n"
        "    int i = 0;\n"
        "    while (i < 5) {\n"
        "        int x = 40 + i * 100;\n"
        "        int h = 20 + i * 30;\n"
        "        rect(x, 300 - h, 60, h, 0x4FA0E0);\n"
        "        i = i + 1;\n"
        "    }\n"
        "\n"
        "    flush();\n"
        "    int j = 0;\n"
        "    while (j < 400) {\n"
        "        wait();\n"
        "        j = j + 1;\n"
        "    }\n"
        "    exit();\n"
        "}\n";
    write(hc, hcSrc, strlen(hcSrc), false);
    }

    // ЫвакCC demo: user functions + recursion, drawn as a bar chart.
    if (!find(g_root, "calc.c")) {
    Node* clc = createFile(g_root, "calc.c");
    const char* ccSrc =
        "// Functions and recursion in YvakCC (open in ЫвакIDE, toggle language to Си)\n"
        "func factorial(int n) {\n"
        "    if (n <= 1) {\n"
        "        return 1;\n"
        "    }\n"
        "    int prev = factorial(n - 1);\n"
        "    return n * prev;\n"
        "}\n"
        "\n"
        "func barColor(int i) {\n"
        "    if (i % 2 == 0) {\n"
        "        return 0x4FA0E0;\n"
        "    }\n"
        "    return 0xE0A04F;\n"
        "}\n"
        "\n"
        "func main() {\n"
        "    clear(0x14171C);\n"
        "    text(20, 20, \"Factorials 1..6, computed recursively\", 0xFFD35C);\n"
        "\n"
        "    int maxW = 560;\n"
        "    int i = 1;\n"
        "    while (i <= 6) {\n"
        "        int f = factorial(i);\n"
        "        int w = f;\n"
        "        if (w > maxW) {\n"
        "            w = maxW;\n"
        "        }\n"
        "        int y = 40 + i * 30;\n"
        "        rect(20, y, w, 20, barColor(i));\n"
        "        i = i + 1;\n"
        "    }\n"
        "\n"
        "    flush();\n"
        "    int j = 0;\n"
        "    while (j < 400) {\n"
        "        wait();\n"
        "        j = j + 1;\n"
        "    }\n"
        "    exit();\n"
        "}\n";
    write(clc, ccSrc, strlen(ccSrc), false);
    }

    // YScript language guide (English, Python-like).
    if (!find(g_root, "GUIDE.txt")) {
    Node* man = createFile(g_root, "GUIDE.txt");
    const char* m =
        "==============================================\n"
        "  YScript - language guide for YvakOS\n"
        "==============================================\n"
        "\n"
        "YScript is a small Python-like language. Source files use the .ys\n"
        "extension and compile to bytecode run by the built-in VM.\n"
        "Numbers: exact 64-bit ints, plus fixed-point floats (16.16).\n"
        "\n"
        "-- Running (from the terminal) --\n"
        "  check <file.ys>   check syntax only\n"
        "  build <file.ys>   compile to bytecode (report size)\n"
        "  run   <file.ys>   run the program\n"
        "  ide  [file.ys]    open the editor (YvakIDE)\n"
        "Top-level code runs directly (no main() required).\n"
        "\n"
        "-- Syntax basics --\n"
        "Indentation defines blocks (use Tab). '#' starts a comment.\n"
        "  x = 5                 # variable\n"
        "  name = \"world\"\n"
        "  print(\"hello\", name)  # -> hello world\n"
        "\n"
        "-- Structs --\n"
        "  struct Point:\n"
        "      x\n"
        "      y\n"
        "  p = Point(10, 20)\n"
        "  print(p.x, p.y); p.x = 99\n"
        "  # fields can hold any value, incl. other structs (see /structs.ys)\n"
        "\n"
        "-- Control flow --\n"
        "  if x > 0:\n"
        "      print(\"positive\")\n"
        "  elif x == 0:\n"
        "      print(\"zero\")\n"
        "  else:\n"
        "      print(\"negative\")\n"
        "\n"
        "  i = 0\n"
        "  while i < 5:\n"
        "      print(i)\n"
        "      i = i + 1\n"
        "      if i == 3:\n"
        "          break        # also: continue\n"
        "\n"
        "  for x in range(1, 5):\n"
        "      print(x)\n"
        "\n"
        "-- Functions --\n"
        "  def add(a, b):\n"
        "      return a + b\n"
        "  print(add(2, 3))\n"
        "Functions may call themselves (recursion).\n"
        "\n"
        "-- Lists --\n"
        "  xs = [10, 20, 30]\n"
        "  print(xs[0], len(xs))\n"
        "  append(xs, 40)\n"
        "  xs[1] = 99\n"
        "  for v in xs:\n"
        "      print(v)\n"
        "\n"
        "-- Operators --\n"
        "  + - * / %          arithmetic ( / is integer when both are ints )\n"
        "  == != < > <= >=    comparison\n"
        "  and or not         logic\n"
        "  & | ^ ~ << >>      bitwise (integers)\n"
        "  0xFF               hex integer literals\n"
        "\n"
        "-- Built-in functions --\n"
        "  print, len, str, int, float, bool, abs\n"
        "  range(n) / range(a,b) / range(a,b,step)\n"
        "  append(list, x), chr(n), ord(s), hex(n), rgb(r,g,b)\n"
        "  input(\"prompt \")  reads a line from the terminal\n"
        "\n"
        "-- System library --\n"
        "Memory (pointers):\n"
        "  p = alloc(64); poke32(p, 123); print(peek32(p)); free(p)\n"
        "  also peek8/16, poke8/16\n"
        "Files:\n"
        "  write_file(path, text); text = read_file(path)\n"
        "  h = open(path, \"r\"|\"w\"|\"a\"); read(h); write(h, s); close(h)\n"
        "Time:\n"
        "  ticks(), uptime(), sleep(ms)\n"
        "Graphics window:\n"
        "  window(title, w, h)\n"
        "  gfx_clear(color), gfx_rect(x,y,w,h,color), gfx_pixel(x,y,color)\n"
        "  gfx_line(x0,y0,x1,y1,color), gfx_text(x,y,str,color), gfx_flush()\n"
        "  colors are 0xRRGGBB or rgb(r,g,b)\n"
        "Interactive (programs run live now, UI stays responsive):\n"
        "  sleep(ms)                # animate without freezing the desktop\n"
        "  name = input(\"prompt \")  # read a line from the terminal\n"
        "  ev = poll_event()        # None, or [type, a, b]; type 1=key (a=char)\n"
        "  press Esc to stop a running program\n"
        "  demos:  run /animate.ys   run /ask.ys\n"
        "Raw:\n"
        "  syscall(n, a, b, c, d)   # 1=ticks 2=uptime 3=sleep 4=alloc 5=free\n"
        "See demos:  run /graphics.ys   run /files.ys\n"
        "\n"
        "==============================================\n"
        "  YvakCC - a C-subset compiler for YvakOS\n"
        "==============================================\n"
        "\n"
        "YvakCC compiles a small subset of C straight to real x86-64 machine\n"
        "code (no bytecode, no VM) and runs it as a ring-3 program, same as\n"
        "any host-built app. Source files use the .c extension.\n"
        "\n"
        "-- Using it --\n"
        "Open a .c file from Files, or run: ide <file.c>\n"
        "Then in YvakIDE use the menu item \"Language: YScript/C\" to switch\n"
        "the editor to C before pressing Check / Run (the editor remembers\n"
        "your last choice, so switch once per session).\n"
        "There is no check/build/run <file.c> shell command yet - use the IDE.\n"
        "\n"
        "-- Syntax --\n"
        "  func name(int a, int b) { ... }   up to 4 params, all type int\n"
        "  int x = expr;                     locals must be initialized\n"
        "  x = expr;  if (c) {..} else {..}  while (c) {..}  return expr;\n"
        "  + - * / %   == != < > <= >=   && ||   !   unary -\n"
        "  decimal and 0x hex integer literals; // line comments\n"
        "A program is one or more func declarations, and must define main().\n"
        "Functions may call each other in any order, including recursion.\n"
        "There are no globals, no structs, no pointers, and string values\n"
        "can only be literal arguments to print()/text() - no string variables.\n"
        "\n"
        "-- Built-in calls (syscall intrinsics) --\n"
        "  exit()  print(\"s\")  getpid()  wait()\n"
        "  clear(color)  rect(x,y,w,h,color)  pixel(x,y,color)\n"
        "  text(x,y,\"s\",color)  flush()\n"
        "  colors are 0xRRGGBB; window canvas is 640x400\n"
        "\n"
        "See demos:  /hello.c (graphics)   /calc.c (functions + recursion)\n"
        "Full reference: cat /docs-yvakcc.txt\n"
        "\n"
        "-- Coming next (later phases) --\n"
        "  Window events + threads + interactive input; structs and\n"
        "  pointers types; building runnable apps (icon in Start menu).\n"
        "\n"
        "Happy hacking!\n";
    write(man, m, strlen(m), false);
    }

    // YvakCC (C-subset compiler) full reference.
    if (!find(g_root, "docs-yvakcc.txt")) {
    Node* ccdoc = createFile(g_root, "docs-yvakcc.txt");
    const char* cd =
        "==============================================\n"
        "  YvakCC - a C-subset compiler for YvakOS\n"
        "==============================================\n"
        "\n"
        "YvakCC (lang/cc.cpp) is a single-pass compiler that turns a small\n"
        "subset of C into real x86-64 machine code - not bytecode, not a VM.\n"
        "It runs inside the kernel itself (no host toolchain involved) and\n"
        "the output is a flat position-independent binary compatible with\n"
        "process::launch(), the same entry point used by apps built on the\n"
        "host and shipped with the OS. Source files use the .c extension.\n"
        "\n"
        "This is v0.1: a small, deliberately restricted language. It is\n"
        "meant to be grown in stages (see the plan in kernel/src/lang/cc.hpp).\n"
        "\n"
        "-- Using it --\n"
        "  1. Open Files and double-click a .c file (routes to YvakIDE), or\n"
        "     run  ide <file.c>  from the terminal.\n"
        "  2. In YvakIDE, use menu \"Language: YScript/C\" (or the button) to\n"
        "     switch the editor to C - it defaults to YScript, and Check/Run\n"
        "     use whichever language is currently selected.\n"
        "  3. Press \"Check\" to compile without launching (syntax + codegen\n"
        "     errors are reported in the console), or \"Run\" to compile and\n"
        "     launch the program as a window (same as any ring-3 app).\n"
        "There is currently no shell check/build/run <file.c> like YScript\n"
        "has for .ys - only the IDE drives YvakCC end to end.\n"
        "\n"
        "-- Program shape --\n"
        "A program is one or more function declarations; nothing may appear\n"
        "outside a function body, and main() (no parameters) is required:\n"
        "\n"
        "  func main() {\n"
        "      print(\"hi\");\n"
        "      exit();\n"
        "  }\n"
        "\n"
        "Functions take 0-4 parameters, always typed 'int', and may call any\n"
        "other function in the file regardless of declaration order,\n"
        "including themselves (recursion works - each call gets its own\n"
        "stack frame):\n"
        "\n"
        "  func factorial(int n) {\n"
        "      if (n <= 1) { return 1; }\n"
        "      return n * factorial(n - 1);\n"
        "  }\n"
        "\n"
        "-- Types and variables --\n"
        "The only type is a 64-bit integer ('int'). There is no float, no\n"
        "char, no string type, no arrays, no structs, no pointers, and no\n"
        "global variables. Locals must be declared with an initializer and\n"
        "are not block-scoped (a variable declared inside an if/while stays\n"
        "visible for the rest of the enclosing function):\n"
        "\n"
        "  int x = 5;        // ok\n"
        "  int y;             // error - v0.1 requires '= value'\n"
        "  x = x + 1;         // assignment to an existing local\n"
        "\n"
        "Up to 16 locals (including parameters) per function, up to 16\n"
        "functions per program, up to 8 arguments per call.\n"
        "\n"
        "-- Statements --\n"
        "  int x = expr;               declare + initialize\n"
        "  x = expr;                   assign\n"
        "  name(args);                 call as a statement\n"
        "  if (expr) { .. } else { .. }   else branch is optional\n"
        "  while (expr) { .. }\n"
        "  return [expr];\n"
        "\n"
        "-- Expressions --\n"
        "  literals: decimal (123) and hex (0xFF); no float literals\n"
        "  unary:    -x   !x\n"
        "  binary:   * / %   + -   < > <= >=   == !=   &&   ||\n"
        "  && and || short-circuit (right side is skipped when possible)\n"
        "  ( expr )  grouping; calls are only valid as primary expressions\n"
        "  no ++ -- += -= etc, no ternary ?:, no comma operator\n"
        "  '/' and '%' are signed integer division/remainder\n"
        "\n"
        "-- Strings --\n"
        "String literals (\"...\") exist ONLY as direct arguments to print()\n"
        "and text() below - there are no string variables, no concatenation,\n"
        "and no way to convert a number to a string. To show a computed\n"
        "value, draw it (e.g. as a bar with rect()) instead of printing it.\n"
        "Escapes: \\n \\t \\\" \\\\ .\n"
        "\n"
        "-- Built-in calls (syscall intrinsics) --\n"
        "These are the only callable names besides functions you define:\n"
        "  exit()                       terminate the program\n"
        "  print(\"text\")                write to the terminal/IDE console\n"
        "  getpid()                     current process id, in the result\n"
        "  wait()                       yield ~one timer tick (10ms)\n"
        "  clear(color)                 fill the program's window\n"
        "  rect(x, y, w, h, color)      filled rectangle\n"
        "  pixel(x, y, color)           single pixel\n"
        "  text(x, y, \"str\", color)     draw text (str MUST be a literal)\n"
        "  flush()                      present the window's canvas\n"
        "Colors are 0xRRGGBB. The program window canvas is 640x400 - draw\n"
        "calls outside that area are simply clipped.\n"
        "A program that opens a window should call flush() after drawing\n"
        "and then wait() in a loop to stay on screen (see /hello.c) - if it\n"
        "returns from main() right away the window closes immediately.\n"
        "\n"
        "-- What's not there yet --\n"
        "for-loops, break/continue, arrays, structs, pointers, floats,\n"
        "strings as values, globals, block scoping, more than int, a\n"
        "shell-level check/build/run for .c files, and file-extension icons\n"
        "for compiled binaries. Treat it as an early, hand-written backend -\n"
        "useful for small self-contained demos, not as a full C compiler.\n"
        "\n"
        "See demos:  ide /hello.c   ide /calc.c\n"
        "YScript reference (the other language on this OS): cat /GUIDE.txt\n"
        "\n"
        "Happy hacking!\n";
    write(ccdoc, cd, strlen(cd), false);
    }
}

} // namespace yvak::fs
