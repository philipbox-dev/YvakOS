// ЫвакОС - редактор текстового режима (F4 в Командире): как edit из DOS.
// Стрелки, Home/End, PgUp/PgDn, ввод, Backspace, Delete, Enter. F2 сохранить, Esc выйти.
#pragma once
#include "text_grid.hpp"
#include "../ui/wm.hpp"

namespace yvak::desk::tgrid {

class Editor {
public:
    static constexpr int MAX_LINES = 1000, MAX_LEN = 240;
    bool open(const char* path);
    void paint(Grid& g, int c, int r, int w, int h);
    // false - редактор закрыт, пора вернуться в Командир.
    bool key(const ui::KeyEvent& e);
    const char* path() const { return path_; }

private:
    u32 text_[MAX_LINES][MAX_LEN];
    int len_[MAX_LINES];
    int n_ = 1;
    int row_ = 0, col_ = 0, top_ = 0, left_ = 0, h_ = 20, w_ = 80;
    bool dirty_ = false, askQuit_ = false;
    char path_[256] = "";
    char msg_[96] = "";
    bool save();
    void insertLine(int at);
    void removeLine(int at);
};
}
