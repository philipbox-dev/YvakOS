// Возможности: что администратор задаёт до первого запуска. Уезжает на диск файлом
// ustanovka.txt (kernel/src/lib/preset.hpp), пароль входа только стойкой суммой.
#pragma once
#include <string>
#include <vector>

struct Feature { const char* ids; const char* ru; const char* en; };   // ids - программы ЫвакОС через запятую
extern const std::vector<Feature> FEATURES;

struct Setup {
    enum Field { NAME, LOGIN, PASS, PASS2, SSID, KEY, FIELDS };
    std::string field[FIELDS];
    std::vector<bool> on = std::vector<bool>(FEATURES.size(), true);
    bool linux = false, english = false;

    bool empty() const;                // ничего не задано, файл не нужен
    std::string problem() const;       // что не так, для человека; пусто - всё годится
    std::string summary() const;       // одной строкой
    std::string text() const;          // готовый файл, пусто если empty()
    static size_t limit(Field f);      // байт
};

// Файл, написанный руками: проверить и заменить открытый пароль суммой. Бросает flash::Error.
std::string finishSetup(const std::string& text);
