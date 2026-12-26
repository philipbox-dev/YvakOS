// ЫвакОС - путь "крошками" в Файлах: каждая папка отдельной кнопкой, стрелка между
// ними открывает список соседей. Щелчок по пустому месту превращает его в строку ввода.
#pragma once
#include "desk.hpp"

namespace yvak::desk {
class CrumbBar : public Widget {
public:
    void paint(Painter& p) override;
    void onMouse(const MouseEvent& e) override;
    int cursor(int x, int y) override { return hit(x, y) >= 0 ? CUR_HAND : CUR_TEXT; }

    void set(fs::Node* dir, const char* icon);
    void setPlain(const char* text, const char* icon);  // "Этот компьютер": папки нет
    // Папка под точкой, чтобы на неё можно было бросить файл.
    fs::Node* folderAt(int x, int y);
    fs::Node* drop = nullptr;       // над ней держат файлы

    Fn<void(fs::Node*, bool)> onGo;    // папка; true - в новой вкладке
    Fn<void()> onEdit;
    Fn<void(fs::Node*, int, int)> onContext;

private:
    static constexpr int MAX = 24;
    struct Part { fs::Node* node; int x, w, chev; };    // chev: где стрелка после имени
    Part parts_[MAX];
    int n_ = 0, first_ = 0;         // first_ > 0: начало пути свёрнуто под "..."
    int hover_ = -1;
    bool hotChev_ = false;
    char icon_[32] = {};
    char plain_[64] = {};
    static const char* nameOf(const fs::Node* n);
    void place();
    int hit(int x, int y, bool* chev = nullptr);
    void siblings(int i);
    void hidden();
};
}
