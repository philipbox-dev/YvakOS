// Ctrl+Z в Файлах: порядок шагов, пачки, повтор, отказы, глубина. Файлы - множество путей.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include "desk/undo_log.hpp"

using namespace yvak;
using namespace yvak::desk;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static std::map<std::string, int> disk;        // путь -> что в нём лежит
static bool mv(const char* a, const char* b) {
    auto it = disk.find(a);
    if (it == disk.end() || disk.count(b)) return false;
    int v = it->second; disk.erase(it); disk[b] = v; return true;
}
static bool trash(const char* p, char* out, int cap) {
    std::string t = std::string("/trash") + strrchr(p, '/');
    while (disk.count(t)) t += "+";
    snprintf(out, (size_t)cap, "%s", t.c_str());
    return mv(p, out);
}
static const UndoLog::Files F = { mv, trash };
static void* al(u64 n) { return malloc(n); }

int main() {
    UndoLog u(al, free);
    CHECK(!u.undoName() && !u.undo(F).what);

    disk = { { "/a/1", 1 } };
    mv("/a/1", "/b/1"); u.add("Перенос", "/a/1", "/b/1");
    auto r = u.undo(F);
    CHECK(r.done == 1 && !r.failed && disk.count("/a/1") && !u.undoName() && u.redoName());
    r = u.redo(F);
    CHECK(r.done == 1 && disk.count("/b/1") && u.undoName() && !u.redoName());

    // Копия: отмена уносит её в Корзину, повтор возвращает, вторая отмена снова в Корзину.
    disk["/b/2"] = 2; u.add("Копирование", "", "/b/2");
    CHECK(u.undo(F).done == 1 && disk.count("/trash/2") && !disk.count("/b/2"));
    CHECK(u.redo(F).done == 1 && disk.count("/b/2"));
    CHECK(u.undo(F).done == 1 && disk.count("/trash/2"));
    u.redo(F);

    // Пачка с зависимыми шагами: старый ушёл в Корзину, новый встал на его место.
    disk = { { "/x", 10 }, { "/n/x", 20 } };
    u.begin("Замена");
    mv("/x", "/trash/x"); u.add("Удаление", "/x", "/trash/x");
    mv("/n/x", "/x"); u.add("Перенос", "/n/x", "/x");
    u32 id = u.end();
    CHECK(id && u.lastId() == id && !strcmp(u.undoName(), "Замена"));
    r = u.undo(F);
    CHECK(r.done == 2 && disk["/x"] == 10 && disk["/n/x"] == 20 && disk.size() == 2);
    r = u.redo(F);
    CHECK(r.done == 2 && disk["/x"] == 20 && disk["/trash/x"] == 10 && disk.size() == 2);
    r = u.undo(F);
    CHECK(r.done == 2 && disk["/x"] == 10 && disk["/n/x"] == 20);

    // Место занято или файла уже нет: остальное из пачки возвращается, неудачное забыто.
    u.reset();
    disk = { { "/t/1", 1 }, { "/t/2", 2 }, { "/t/3", 3 } };
    u.begin("Удаление");
    for (const char* n : { "1", "2", "3" }) {
        std::string a = std::string("/t/") + n, b = std::string("/trash/") + n;
        mv(a.c_str(), b.c_str()); u.add("Удаление", a.c_str(), b.c_str());
    }
    u.end();
    disk["/t/2"] = 99; disk.erase("/trash/3");
    r = u.undo(F);
    CHECK(r.done == 1 && r.failed == 2 && disk["/t/1"] == 1 && disk["/t/2"] == 99);
    CHECK(u.redo(F).done == 1);

    // Новое действие стирает повтор; пустая пачка не записывается; глубина ограничена.
    u.undo(F);
    u.add("Создание", "", "/new");
    CHECK(!u.redoName());
    u.begin("Пусто"); CHECK(u.end() == 0 && !strcmp(u.undoName(), "Создание"));
    CHECK(u.end() == 0);                                        // лишний end ничего не ломает
    for (int i = 0; i < 100; ++i) u.add("Много", "/p", "/q");
    int n = 0; while (u.undoName()) { u.undo(F); ++n; }
    CHECK(n == UndoLog::DEPTH);
    u.reset();
    if (fails) { printf("undo: провалов %d\n", fails); return 1; }
    printf("undo: ok\n");
}
