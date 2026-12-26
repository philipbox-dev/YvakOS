// ЫвакОС - поиск по всему: программы, разделы настроек, команды оболочки,
// файлы и вопрос Разуму. Его показывает Пуск (Win, Win+S).
//
// Ввод не ждёт поиска: программы, настройки и команды находятся сразу, а
// файлы ищутся по кускам в несколько миллисекунд за такт, пока человек
// печатает дальше. Ответ Разума идёт потоком уже в его окне.
#pragma once
#include "../types.h"

namespace yvak::desk::search {

enum Kind : u8 { K_APP, K_PROGRAM, K_MYAPP, K_SETTING, K_COMMAND, K_FILE, K_ASK };

struct Hit {
    Kind kind;
    i16  idx;            // номер программы, своего приложения или раздела
    bool dir;            // у файла: это папка
    char title[64];
    char sub[128];
    char icon[32];
    char path[200];      // файл: полный путь; команда: что набрать
};

constexpr int MAX_HITS = 40;

class Engine {
public:
    Engine();
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Новый запрос: быстрые части находятся сразу, обход файлов начинается заново.
    void setQuery(const char* q);
    // Продолжить обход файлов не дольше budgetMs. true, если нашлось новое.
    bool step(u32 budgetMs);
    bool busy() const { return sp_ > 0 && files_ < MAX_FILES; }

    int count() const { return n_; }
    const Hit& at(int i) const { return hits_[i]; }
    // Открыть найденное. Вызывать после закрытия Пуска.
    static void open(const Hit& h);
    static const char* kindName(Kind k);

private:
    static constexpr int MAX_FILES = 16, STACK = 96, MAX_COMMANDS = 5;
    struct Dir { char path[200]; };

    void add(const Hit& h);
    void findFast();
    void restartWalk();
    void push(const char* path);

    char q_[96] = {};
    Hit hits_[MAX_HITS];
    int n_ = 0;
    bool ask_ = false;     // последний пункт - "Спросить Разум"
    Dir* stack_;
    int sp_ = 0, files_ = 0;
    char home_[200] = {};
};

// Есть ли needle в hay без учёта регистра (латиница и кириллица).
bool contains(const char* hay, const char* needle);

}
