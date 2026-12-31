// То, что у каждой системы своё: окно, выбор файла, права на запись.
#pragma once
#include "canvas.hpp"
#include "disk.hpp"

namespace os {
struct Input {
    enum Kind { MOVE, DOWN, WHEEL, ENTER, ESCAPE, TEXT, BACKSPACE, TAB } kind;
    int x = 0, y = 0;                         // логические точки; у WHEEL y - шаги
    uint32_t cp = 0;                          // знак у TEXT
};
struct App {
    virtual ~App() = default;
    virtual void input(const Input& e) = 0;
    virtual bool tick() = 0;                  // раз в 50 мс; true - перерисовать
    virtual void paint(Canvas& c) = 0;
    virtual bool canClose() = 0;
};
constexpr int TICK_MS = 50;
bool english();
// false - окно не открылось.
bool window(App& app, int w, int h, const std::string& title);
void quit();                                  // попросить окно закрыться
std::string pickImage();                      // пусто - передумали; зовётся из потока
std::string downloads();
void openUrl(const std::string& url);
// Записать образ с нужными правами. Бросает flash::Error.
void burn(const flash::Order& order, const flash::Progress& progress);
extern const char* const NAME;                // win или linux, для статистики
}
