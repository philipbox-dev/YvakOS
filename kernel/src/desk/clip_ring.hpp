// ЫвакОС - что помнит история буфера обмена: порядок, повторы, закреплённое, вытеснение
// и запись закреплённого в файл. Без ядра и окон, проверяется тестом (tests/test_cliphist.cpp).
#pragma once
#include "../types.h"
#include "../lib/string.h"

namespace yvak::desk {
struct ClipItem {
    u8* data = nullptr;          // текст или пиксели строка к строке
    u64 len = 0;                 // байт
    int w = 0, h = 0, scale = 1; // у картинки размер в пикселях, у текста нули
    bool pinned = false;
    u64 at = 0;                  // когда скопировали
    bool image() const { return w > 0; }
};

class ClipRing {
public:
    static constexpr int MAX = 50;
    static constexpr u64 LIMIT = 96ull << 20;     // столько памяти на всё вместе
    static constexpr u64 TEXT_MAX = 1ull << 20;   // длинный текст в историю не идёт

    explicit ClipRing(void (*release)(void*)) : release_(release) {}
    int count() const { return n_; }
    const ClipItem& at(int i) const { return it_[i]; }
    u64 bytes() const { return bytes_; }

    // Забирает данные себе. Такое уже есть - запись переезжает наверх вместе с булавкой.
    void add(ClipItem x) {
        for (int i = 0; i < n_; ++i) {
            const ClipItem& o = it_[i];
            if (o.len != x.len || o.w != x.w || o.h != x.h || memcmp(o.data, x.data, x.len)) continue;
            x.pinned = x.pinned || o.pinned;
            remove(i);
            break;
        }
        if (n_ == MAX && !dropOldest(0)) { release_(x.data); return; }
        for (int i = n_; i > 0; --i) it_[i] = it_[i - 1];
        it_[0] = x;
        ++n_;
        bytes_ += x.len;
        while (bytes_ > LIMIT && dropOldest(1)) {}
    }
    void remove(int i) {
        if (i < 0 || i >= n_) return;
        bytes_ -= it_[i].len;
        release_(it_[i].data);
        for (; i + 1 < n_; ++i) it_[i] = it_[i + 1];
        it_[--n_] = ClipItem{};
    }
    void setPinned(int i, bool on) { if (i >= 0 && i < n_) it_[i].pinned = on; }
    void clear(bool keepPinned) {
        for (int i = n_ - 1; i >= 0; --i) if (!keepPinned || !it_[i].pinned) remove(i);
    }

    // Закреплённый текст в файл: заголовок, дальше длина, перевод строки, сами байты.
    // Картинки не пишу: одна такая больше всех настроек вместе. out == nullptr - только размер.
    u64 save(u8* out) const {
        u64 k = 0;
        auto put = [&](const void* p, u64 l) { if (out) memcpy(out + k, p, l); k += l; };
        put(HEAD, HEAD_LEN);
        for (int i = n_ - 1; i >= 0; --i) {            // снизу вверх, чтобы загрузка вернула порядок
            if (!it_[i].pinned || it_[i].image()) continue;
            char num[24]; int d = 0; u64 v = it_[i].len;
            do { num[d++] = (char)('0' + v % 10); v /= 10; } while (v);
            for (int a = 0, b = d - 1; a < b; ++a, --b) { char t = num[a]; num[a] = num[b]; num[b] = t; }
            num[d++] = '\n';
            put(num, (u64)d);
            put(it_[i].data, it_[i].len);
        }
        return k;
    }
    // Файл мог испортиться: на первой странной длине чтение кончается, что успели - остаётся.
    void load(const u8* p, u64 n, void* (*alloc)(u64)) {
        if (n < HEAD_LEN || memcmp(p, HEAD, HEAD_LEN)) return;
        u64 k = HEAD_LEN;
        while (k < n) {
            u64 len = 0; int digits = 0;
            while (k < n && p[k] >= '0' && p[k] <= '9' && digits < 9) { len = len * 10 + (u64)(p[k++] - '0'); ++digits; }
            if (!digits || k >= n || p[k] != '\n') return;
            ++k;
            if (!len || len > TEXT_MAX || len > n - k) return;
            u8* d = (u8*)alloc(len);
            if (!d) return;
            memcpy(d, p + k, len);
            k += len;
            add({ d, len, 0, 0, 1, true, 0 });
        }
    }

private:
    static constexpr const char* HEAD = "YVAKCLIP 1\n";
    static constexpr u64 HEAD_LEN = 11;
    void (*release_)(void*);
    ClipItem it_[MAX];
    int n_ = 0;
    u64 bytes_ = 0;

    // Самая старая незакреплённая, не выше from: только что скопированное не выбрасывается.
    bool dropOldest(int from) {
        for (int i = n_ - 1; i >= from; --i) if (!it_[i].pinned) { remove(i); return true; }
        return false;
    }
};
}
