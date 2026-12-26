// ЫвакОС - панель "Проблемы" и палитра команд ЫвакIDE: разбор ошибок и поиск.
#include <cassert>
#include <cstdio>
#include <cstring>
#include "desk/ide_parts.hpp"
#include "desk/ide_complete.hpp"

using namespace yvak;

int main() {
    ide::Problem p;
    assert(ide::parseLine("строка 12: неизвестное имя (возле \"x\")", (int)strlen("строка 12: неизвестное имя (возле \"x\")"), p));
    assert(p.line == 12 && !strcmp(p.msg, "неизвестное имя (возле \"x\")"));
    const char* ys = "line 3: error: expected expression";
    assert(ide::parseLine(ys, (int)strlen(ys), p) && p.line == 3 && !strcmp(p.msg, "expected expression"));
    const char* js = "SyntaxError: unexpected token in expression: ')' at <input>:7";
    assert(ide::parseLine(js, (int)strlen(js), p) && p.line == 7);
    assert(!ide::parseLine("Ошибок нет.", (int)strlen("Ошибок нет."), p));
    {
        // Python: трассировка пропускается, ошибка берётся из итоговой строки.
        const char* tb = "Traceback (most recent call last):\n"
                         "  File \"main.py\", line 4, in <module>\n"
                         "  File \"main.py\", line 2, in f\n"
                         "TypeError: unsupported types for __add__: 'int', 'str'\n"
                         "строка 2: TypeError: unsupported types for __add__: 'int', 'str'\n";
        ide::Problem pp[4];
        int k = ide::parseAll(tb, (int)strlen(tb), pp, 4);
        assert(k == 1 && pp[0].line == 2 && !strcmp(pp[0].msg, "TypeError: unsupported types for __add__: 'int', 'str'"));
    }

    const char* out = "строка 2: раз\nстрока 2: снова\nчто-то\nline 9: error: два\n";
    ide::Problem all[8];
    int n = ide::parseAll(out, (int)strlen(out), all, 8);
    assert(n == 2 && all[0].line == 2 && all[1].line == 9);

    // Длинное сообщение режется по границе буквы.
    char longMsg[400] = "строка 1: ";
    for (int i = 0; i < 100; ++i) strcat(longMsg, "ы");
    assert(ide::parseLine(longMsg, (int)strlen(longMsg), p));
    assert(strlen(p.msg) % 2 == 0);

    assert(ide::fuzzy("Запустить программу", "зап"));
    assert(ide::fuzzy("Запустить программу", "ЗП"));
    assert(ide::fuzzy("Сохранить как", "сохр как"));
    assert(!ide::fuzzy("Проверить", "запуск"));
    assert(ide::fuzzy("src/main.c", "mc"));
    assert(ide::fuzzy("что угодно", ""));
    // Автодополнение: слово под курсором и модуль перед точкой.
    {
        const char* t = "import yvak\nyvak.ci";
        int st; char mod[32];
        ide::wordAt(t, (int)strlen(t), st, mod, sizeof(mod));
        assert(!strcmp(t + st, "ci") && !strcmp(mod, "yvak"));
        ide::Cand c[16];
        int k = ide::complete(ide::LANG_PY, "ci", 2, mod, t, (int)strlen(t), st, c, 16);
        assert(k == 1 && !strcmp(c[0].name, "circle") && strstr(c[0].hint, "fill"));
        // Без модуля: слова языка и из текста, длинное своё слово тоже.
        const char* t2 = "score_total = 1\nprint(sc";
        ide::wordAt(t2, (int)strlen(t2), st, mod, sizeof(mod));
        assert(!mod[0]);
        k = ide::complete(ide::LANG_PY, "sc", 2, mod, t2, (int)strlen(t2), st, c, 16);
        bool found = false;
        for (int i = 0; i < k; ++i) if (!strcmp(c[i].name, "score_total")) found = true;
        assert(found);
        // "pr" -> print первым (точное начало, короче); набранное целиком не предлагается.
        k = ide::complete(ide::LANG_PY, "pr", 2, "", "", 0, 0, c, 16);
        assert(k >= 1 && !strcmp(c[0].name, "print"));
        k = ide::complete(ide::LANG_PY, "print", 5, "", "", 0, 0, c, 16);
        for (int i = 0; i < k; ++i) assert(strcmp(c[i].name, "print"));
        // Русские имена в Python - тоже слова.
        const char* t3 = "счёт_игрока = 0\nсч";
        ide::wordAt(t3, (int)strlen(t3), st, mod, sizeof(mod));
        k = ide::complete(ide::LANG_PY, t3 + st, (int)strlen(t3 + st), mod, t3, (int)strlen(t3), st, c, 16);
        assert(k == 1 && !strcmp(c[0].name, "счёт_игрока"));
        // Переполнение списка: остаются лучшие.
        k = ide::complete(ide::LANG_PY, "", 0, "", "", 0, 0, c, 4);
        assert(k == 4);
    }
    // Комментирование строк: туда и обратно, отступ сохраняется, пустые строки не трогаются.
    {
        const char* src = "def f():\n    x = 1\n\n    return x";
        char a[256], b[256];
        int na = ide::toggleComment(src, (int)strlen(src), "#", a, sizeof(a));
        assert(!strcmp(a, "# def f():\n#     x = 1\n\n#     return x") && na == (int)strlen(a));
        ide::toggleComment(a, (int)strlen(a), "#", b, sizeof(b));
        assert(!strcmp(b, src));
        const char* ind = "    a()\n    b()";
        ide::toggleComment(ind, (int)strlen(ind), "//", a, sizeof(a));
        assert(!strcmp(a, "    // a()\n    // b()"));
    }
    // Поиск без учёта регистра, кириллица тоже.
    assert(ide::findCI("Привет, Мир", (int)strlen("Привет, Мир"), "мир") == (int)strlen("Привет, "));
    assert(ide::findCI("print(X)", 8, "x)") == 6);
    assert(ide::findCI("abc", 3, "abd") == -1);

    // Переименование: целые слова в коде, строки и комментарии целы.
    {
        const char* src = "count = 0  # count\nfor i in range(3):\n    count += i\nprint('count', count, counter, obj.count)\n";
        char out[512];
        int n = ide::renameWord(src, (int)strlen(src), "count", "total", ide::LANG_PY, out, sizeof(out));
        assert(n == 3);
        assert(!strcmp(out, "total = 0  # count\nfor i in range(3):\n    total += i\nprint('count', total, counter, obj.count)\n"));
        // Тройные кавычки и русские имена.
        const char* s2 = "счёт = 1\n\"\"\"счёт тут текст\"\"\"\nprint(счёт)\n";
        n = ide::renameWord(s2, (int)strlen(s2), "счёт", "итог", ide::LANG_PY, out, sizeof(out));
        assert(n == 2 && strstr(out, "итог = 1") && strstr(out, "\"\"\"счёт тут текст\"\"\"") && strstr(out, "print(итог)"));
        // Си: // и /* */ не трогаем, экранированная кавычка не рвёт строку.
        const char* s3 = "int x = 1; /* x */ // x\nputs(\"\\\" x\"); x++;\n";
        n = ide::renameWord(s3, (int)strlen(s3), "x", "y", ide::LANG_C, out, sizeof(out));
        assert(n == 2 && !strcmp(out, "int y = 1; /* x */ // x\nputs(\"\\\" x\"); y++;\n"));
        // Мало места - честный отказ.
        assert(ide::renameWord(src, (int)strlen(src), "count", "a_very_long_name_here", ide::LANG_PY, out, 40) == -1);
        assert(ide::validIdent("итог_2") && !ide::validIdent("2x") && !ide::validIdent("a b") && !ide::validIdent(""));
    }
    puts("ide_parts: ok");
    return 0;
}
