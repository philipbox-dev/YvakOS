// ЫвакОС - Командир: двухпанельный файловый менеджер текстового режима.
// Клавиши как у Нортона: Tab панель, Enter войти, F3 смотреть, F4 править,
// F5 копировать, F6 перенести, F7 папка, F8 удалить.
#pragma once
#include "text_grid.hpp"
#include "../ui/wm.hpp"
#include "../fs/ramfs.hpp"

namespace yvak::desk::tgrid {

struct Panel {
    static constexpr int MAX = 512;
    char path[256] = "/";
    fs::Node* items[MAX];
    int n = 0;
    int cur = 0, top = 0;
    bool up = false;            // первая строка - ".."
    fs::Node* dir() const;
    void load();
    void enter(fs::Node* d);
    fs::Node* selected() const;  // nullptr на ".."
};

class Commander {
public:
    // Что попросить у текстового экрана: эти вещи Командир сам не делает.
    enum Req { NONE, RUN, VIEW, EDIT, OPEN };

    void init(const char* left, const char* right);
    void refresh();
    void paint(Grid& g, int c, int r, int w, int h);
    // cmd - строка для консоли (RUN) или путь файла (VIEW, EDIT, OPEN).
    Req key(const ui::KeyEvent& e, char* cmd, int cap);
    Req click(int col, int row, bool dbl, char* cmd, int cap);
    const char* status() const { return status_; }

private:
    Panel p_[2];
    int act_ = 0;
    int c_ = 0, r_ = 0, w_ = 80, h_ = 25;   // где нарисован, для мыши
    // Строка вопроса внизу: имя новой папки или "удалить? (д/н)".
    enum Ask { ASK_NONE, ASK_MKDIR, ASK_DELETE };
    Ask ask_ = ASK_NONE;
    char answer_[96] = "";
    int alen_ = 0;
    char status_[160] = "";

    void paintPanel(Grid& g, int idx, int c, int r, int w, int h);
    Req activate(char* cmd, int cap);
    void copyOrMove(bool move);
    void finishAsk(bool yes);
    void setStatus(const char* a, const char* b = nullptr);
    int rowsVisible() const { return h_ - 4; }
};
}
