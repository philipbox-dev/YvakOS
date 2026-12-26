// ЫвакОС - вкладки окна "Файлы": у каждой своя папка и своя история, как в Dolphin.
// Модель без окон и файловой системы (папка тут просто указатель), её гоняет тест.
#pragma once

namespace yvak::desk {
struct FileTab {
    static constexpr int HIST = 64;
    void* dir = nullptr;
    void* hist[HIST] = {};
    int nh = 0, hpos = -1;
    char name[48] = {};     // своё имя вкладки, пустое - имя папки
    bool pinned = false;    // закреплена: стоит слева, узкая, случайно не закрывается
    int tint = 0;           // цветная метка, 0 - без неё
};

class FileTabs {
public:
    static constexpr int MAX = 12;
    FileTab tab[MAX];
    int n = 0, cur = -1;

    // Новая вкладка встаёт справа от текущей, как в браузере. -1, если места нет.
    int open(void* dir) {
        if (n >= MAX) return -1;
        int at = cur + 1, pins = pinnedCount();
        if (at < pins) at = pins;
        for (int i = n; i > at; --i) tab[i] = tab[i - 1];
        tab[at] = FileTab();
        tab[at].dir = dir;
        tab[at].hist[0] = dir;
        tab[at].nh = 1; tab[at].hpos = 0;
        ++n;
        cur = at;
        return at;
    }

    // После закрытия активной выбирается соседняя справа, а если её нет - слева.
    void close(int i) {
        if (i < 0 || i >= n || n <= 1) return;
        for (int k = i; k < n - 1; ++k) tab[k] = tab[k + 1];
        --n;
        if (cur > i) --cur;
        else if (cur == i && cur >= n) cur = n - 1;
    }

    // Закреплённые вкладки массовое закрытие не трогает.
    void closeOthers(int i) { if (valid(i)) keepOnly(i, 0, n); }
    void closeLeft(int i) { if (valid(i)) keepOnly(i, 0, i); }
    void closeRight(int i) { if (valid(i)) keepOnly(i, i + 1, n); }

    bool valid(int i) const { return i >= 0 && i < n; }
    int pinnedCount() const { int k = 0; while (k < n && tab[k].pinned) ++k; return k; }

    // Перетащить вкладку на место to. Закреплённые и обычные не перемешиваются.
    int move(int from, int to) {
        if (!valid(from)) return -1;
        int pins = pinnedCount();
        int lo = tab[from].pinned ? 0 : pins, hi = tab[from].pinned ? pins - 1 : n - 1;
        to = to < lo ? lo : to > hi ? hi : to;
        FileTab t = tab[from];
        for (int i = from; i < to; ++i) tab[i] = tab[i + 1];
        for (int i = from; i > to; --i) tab[i] = tab[i - 1];
        tab[to] = t;
        if (cur == from) cur = to;
        else if (from < cur && cur <= to) --cur;
        else if (to <= cur && cur < from) ++cur;
        return to;
    }

    // Закрепить или отпустить: вкладка переезжает к границе закреплённых.
    int pin(int i, bool on) {
        if (!valid(i) || tab[i].pinned == on) return i;
        int pins = pinnedCount();
        if (on) { int at = move(i, pins); tab[at].pinned = true; return at; }
        int at = move(i, pins - 1);
        tab[at].pinned = false;
        return at;
    }

    void next(int dir) { if (n) cur = ((cur + dir) % n + n) % n; }

    // Убрать вкладку из окна, чтобы отдать её новому окну ("Отделить").
    bool detach(int i, FileTab& out) {
        if (i < 0 || i >= n || n <= 1) return false;
        out = tab[i];
        close(i);
        return true;
    }

private:
    // Убрать незакреплённые вкладки из [a, b), кроме i.
    void keepOnly(int i, int a, int b) {
        int k = 0, nc = -1, at = 0;
        for (int j = 0; j < n; ++j) {
            if (j >= a && j < b && j != i && !tab[j].pinned) continue;
            if (j == cur) nc = k;
            if (j == i) at = k;
            if (k != j) tab[k] = tab[j];
            ++k;
        }
        n = k;
        cur = nc >= 0 ? nc : at;
    }
};
}
