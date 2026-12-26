// ЫвакОС - полоса вкладок, общая для Файлов и Терминала: рисование, мышь,
// перетаскивание, закреплённые вкладки, кнопка "+" и инструменты справа.
#pragma once
#include "desk.hpp"
#include "files_tabs.hpp"

namespace yvak::desk {
constexpr int FILE_TAB_H = 40;
constexpr int TAB_TINTS = 7;    // сколько цветных меток, считая "без метки"
Color tabTint(int i);

enum TabAct { TAB_NONE, TAB_USED, TAB_SWITCH, TAB_CLOSE, TAB_NEW, TAB_MENU, TAB_TOOL, TAB_DETACH };
struct TabEvent { TabAct act = TAB_NONE; int tab = -1; };
struct TabTool { const char* icon; int id; bool on; };

class TabBar {
public:
    static constexpr int MAX_TOOLS = 4;

    Fn<void(int, char*, int)> label;        // подпись вкладки
    Fn<const char*(int)> icon;              // её значок
    bool canDetach = false;                 // вынесли вкладку из полосы - отдельное окно
    bool busy = false;                      // в текущей вкладке идёт работа: точка вместо значка
    // Терминал красит полосу под свою схему, остальные берут цвета темы.
    bool custom = false;
    Color back = 0, front = 0, mark = 0;
    TabTool tools[MAX_TOOLS] = {};
    int ntools = 0;
    int dropTab = -1;                       // над этой вкладкой держат файлы

    void paint(Painter& p, Rect strip, const FileTabs& t);
    TabEvent mouse(const MouseEvent& e, Rect strip, FileTabs& t);
    int tabAt(Rect strip, const FileTabs& t, int x, int y);
    bool dragging() const { return down_ >= 0; }
    // Шаг анимации. true - вкладки ещё едут на места.
    bool tick(Rect strip, const FileTabs& t);
    bool moving() const { return moving_; }

private:
    int view(Rect strip) const;
    int width(Rect strip, const FileTabs& t, int i) const;
    int target(Rect strip, const FileTabs& t, int i) const;
    void sync(Rect strip, const FileTabs& t);
    Rect rect(Rect strip, const FileTabs& t, int i) const;
    Rect closeRect(Rect r) const;
    Rect plusRect(Rect strip, const FileTabs& t) const;
    Rect toolRect(Rect strip, int i) const;
    void paintTab(Painter& p, Rect r, const FileTabs& t, int i, bool lifted);

    float pos_[FileTabs::MAX] = {};
    int n_ = -1, w_ = 0, cur_ = -1, scroll_ = 0;
    int hover_ = -1, hot_ = 0;              // hot_: 1 крестик, 2 плюс, 3+ инструменты
    int down_ = -1, downX_ = 0, grab_ = 0, dragX_ = 0;
    bool lifted_ = false, tearing_ = false, moving_ = false;
};
}
