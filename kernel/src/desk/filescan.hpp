// ЫвакОС - обход папки со всем содержимым в потоке bgjob: имена, размеры, кто в ком.
// Дети одной папки лежат подряд, родитель всегда раньше детей.
#pragma once
#include "../doc/rich.hpp"
#include "../fs/ramfs.hpp"
#include "../ui/fn.hpp"

namespace yvak::desk {
struct ScanNode {
    u32 parent, name;
    u32 first, count;                    // дети
    u64 size;                            // у папки после sumUp - всё содержимое
    u32 mtime;
    bool dir;
};

class FileScan {
public:
    static constexpr u32 ROOT = 0;
    // each зовётся для каждого файла и папки кроме корня. hidden: заходить ли в скрытые.
    bool run(const char* root, bool hidden, const volatile bool& stop, ui::Fn<void(u32)> each = nullptr);
    void sumUp();
    u32 size() const { return (u32)nodes_.size(); }
    const ScanNode& at(u32 i) const { return nodes_[i]; }
    const char* name(u32 i) const { return names_.data() + nodes_[i].name; }
    void path(u32 i, char* out, int cap) const;
    volatile u32 seen = 0;               // сколько файлов прошли, для строки состояния

private:
    bool addDir(u32 i, const char* path, bool hidden);
    doc::Vec<ScanNode> nodes_;
    doc::Vec<char> names_;
};

// Читает кусок файла под замком дерева. Возвращает прочитанное, -1 - файла уже нет.
i64 readPiece(const char* path, u64 off, void* buf, u64 n);

// Сортировка кучей, на месте. less(a, b) - a раньше b.
template <typename T, typename L>
void sortHeap(T* a, u32 n, L less) {
    auto sift = [&](u32 i, u32 end) {
        for (;;) {
            u32 k = i * 2 + 1;
            if (k >= end) return;
            if (k + 1 < end && less(a[k], a[k + 1])) ++k;
            if (!less(a[i], a[k])) return;
            T t = a[i]; a[i] = a[k]; a[k] = t;
            i = k;
        }
    };
    for (u32 i = n / 2; i-- > 0;) sift(i, n);
    for (u32 e = n; e-- > 1;) { T t = a[0]; a[0] = a[e]; a[e] = t; sift(0, e); }
}
}
