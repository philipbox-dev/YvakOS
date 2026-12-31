// Запись открытых окон: туда и обратно, обрезка по размеру, мусор вместо файла.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "desk/session_state.hpp"
using namespace yvak::desk::sess;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static Win win(const char* app, int x) { Win w; strcpy(w.app, app); w.desk = 2; w.x = x; w.y = -5; w.w = 800; w.h = 600; w.flags = S_MAX | S_ACTIVE; w.current = 1; return w; }

int main() {
    char b[4096], it[256];
    Writer w(b, sizeof b);
    w.begin(win("files", -40)); w.item("/home/phil/Документы"); w.item(""); w.item("/a b"); w.item("два\nряда"); w.end();
    w.begin(win("calc", 7)); w.end();
    Reader r(b, w.length());
    Win g;
    CHECK(r.window(g) && !strcmp(g.app, "files") && g.desk == 2 && g.x == -40 && g.y == -5 && g.w == 800 && g.h == 600 && g.flags == 5 && g.current == 1);
    CHECK(r.item(it, sizeof it) && !strcmp(it, "/home/phil/Документы"));
    CHECK(r.item(it, sizeof it) && !strcmp(it, "/a b"));
    CHECK(!r.item(it, sizeof it));
    CHECK(r.window(g) && !strcmp(g.app, "calc") && g.x == 7 && !r.item(it, sizeof it) && !r.window(g));

    // Не дочитали вкладки - следующее окно всё равно находится.
    Reader r2(b, w.length());
    CHECK(r2.window(g) && r2.window(g) && !strcmp(g.app, "calc"));

    // Места на второе окно нет: остаётся целое первое.
    char s[80];
    Writer t(s, sizeof s);
    t.begin(win("files", 1)); t.item("/a"); t.end();
    int one = t.length();
    t.begin(win("notepad", 2)); t.item("/очень/длинный/путь/который/сюда/уже/не/поместится/никак"); t.end();
    CHECK(t.length() == one && (int)strlen(s) == one);

    srand(3);
    for (int k = 0; k < 200000; ++k) {
        int n = rand() % 64;
        char* m = (char*)malloc((size_t)n + 1);          // ровно по размеру: выход за край увидит ASan
        for (int i = 0; i < n; ++i) m[i] = "@\t\n-,19ab\xD0"[rand() % 10];
        Reader q(m, n);
        char small[8];
        int guard = 0;
        while (q.window(g) && ++guard < 100) while (q.item(small, sizeof small) && ++guard < 100) {}
        CHECK(guard < 100);
        free(m);
    }
    if (fails) { printf("session: провалов %d\n", fails); return 1; }
    printf("session: ok\n");
}
