// ЫвакОС - выделение нескольких файлов: Ctrl, Shift, рамка. Модель хранит номера
// строк и ничего не знает об окнах, её гоняет тест.
#pragma once

namespace yvak::desk {
class FileMarks {
public:
    static constexpr int MAX = 1024;
    bool on[MAX] = {};
    int anchor = -1;

    void clear() { for (bool& b : on) b = false; }
    bool has(int i) const { return i >= 0 && i < MAX && on[i]; }
    int count(int n) const { int c = 0; for (int i = 0; i < n && i < MAX; ++i) c += on[i]; return c; }
    int first(int n) const { for (int i = 0; i < n && i < MAX; ++i) if (on[i]) return i; return -1; }

    void single(int i) { clear(); if (i >= 0 && i < MAX) on[i] = true; anchor = i; }
    void toggle(int i) { if (i < 0 || i >= MAX) return; on[i] = !on[i]; anchor = i; }
    void all(int n) { for (int i = 0; i < MAX; ++i) on[i] = i < n; }
    // От якоря до i. keep - добавить к тому, что уже выделено (Ctrl+Shift).
    void range(int i, bool keep) {
        if (i < 0 || i >= MAX) return;
        if (!keep) clear();
        if (anchor < 0) anchor = i;
        int a = anchor < i ? anchor : i, b = anchor < i ? i : anchor;
        for (int k = a; k <= b; ++k) on[k] = true;
    }

    // Нажатие мышью. true - щёлкнули по уже выделенному без клавиш: вдруг сейчас
    // потащат всю пачку, поэтому снять остальное надо, только когда кнопку отпустят.
    bool press(int i, bool left, bool ctrl, bool shift) {
        if (i < 0) { if (!ctrl && !shift) { clear(); anchor = -1; } return false; }
        if (left && shift) { range(i, ctrl); return false; }
        if (left && ctrl) { toggle(i); return false; }
        if (has(i)) return left;
        single(i);
        return false;
    }
};
}
