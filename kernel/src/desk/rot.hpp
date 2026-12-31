// ЫвакОС - порча картинки для ЫВАК-667: сдвиги строк, чужие блоки, распад на каналы, потёки.
// Портится копия кадра, целый кадр лежит рядом, heal() возвращает его клетка за клеткой.
// Чистый код, проверяет tests/test_rot.cpp.
#pragma once
#include "../types.h"

namespace yvak::desk {
class Rot {
public:
    static constexpr int MAX_W = 8192, CELL_W = 48, CELL_H = 12;

    // Обе картинки w на h точек подряд, без хвостов строк.
    Rot(u32* px, const u32* clean, int w, int h, u32 seed) : px_(px), clean_(clean), w_(w), h_(h), seed_(seed | 1) {}

    u32 rnd() { seed_ = seed_ * 1103515245u + 12345u; return seed_ >> 8; }
    int below(int n) { return n > 0 ? (int)(rnd() % (u32)n) : 0; }

    // power 0..100: сколько и насколько крупно ломать за один шаг.
    void step(int power) {
        if (w_ < 64 || h_ < 64 || w_ > MAX_W) return;
        const int n = 1 + power / 8;
        for (int i = 0; i < n; ++i) {
            const int kind = below(100);
            if (kind < 35) tear(below(h_), 1 + below(4 + power / 3), below(w_ * (5 + power) / 200) - w_ * (5 + power) / 400);
            else if (kind < 60) misplace(16 + below(40 + power * 4), 4 + below(8 + power));
            else if (kind < 75) channels(below(h_), 2 + below(6 + power), 2 + below(4 + power / 3));
            else if (kind < 90) melt(below(w_), 4 + below(20 + power), 1 + below(2 + power / 6));
            else garble(8 + below(20 + power * 3), 4 + below(4 + power / 2));
        }
    }

    // done 0..256: доля клеток, которые уже встали на место.
    void heal(int done) {
        for (int y = 0, r = 0; y < h_; y += CELL_H, ++r)
            for (int x = 0, c = 0; x < w_; x += CELL_W, ++c) {
                u32 k = (u32)(r * 7919 + c * 104729) * 2654435761u;
                k = (k ^ k >> 15) * 0x85EBCA6Bu;                     // без этого клетки встают ровной лесенкой
                k = (k ^ k >> 13) * 0xC2B2AE35u;
                if ((int)(k >> 24) >= done) continue;
                const int x1 = x + CELL_W < w_ ? x + CELL_W : w_, y1 = y + CELL_H < h_ ? y + CELL_H : h_;
                for (int j = y; j < y1; ++j) for (int i = x; i < x1; ++i) row(j)[i] = clean_[(i64)j * w_ + i];
            }
    }

private:
    u32* row(int y) { return px_ + (i64)y * w_; }

    void tear(int y, int h, int dx) {
        dx = ((dx % w_) + w_) % w_;
        for (int j = y; j < y + h && j < h_; ++j) {
            u32* d = row(j);
            for (int i = 0; i < w_; ++i) line_[i] = d[i];
            for (int i = 0; i < w_; ++i) d[(i + dx) % w_] = line_[i];
        }
    }

    void misplace(int w, int h) {
        if (w > w_ / 2) w = w_ / 2;
        if (h > h_ / 2) h = h_ / 2;
        const int sx = below(w_ - w), sy = below(h_ - h), dx = below(w_ - w), dy = below(h_ - h);
        const u32 mask = below(4) ? 0 : (0x00FF0000u >> (8 * below(3)));
        for (int j = 0; j < h; ++j) {
            for (int i = 0; i < w; ++i) line_[i] = row(sy + j)[sx + i] ^ mask;
            for (int i = 0; i < w; ++i) row(dy + j)[dx + i] = line_[i];
        }
    }

    void channels(int y, int h, int dx) {
        for (int j = y; j < y + h && j < h_; ++j) {
            u32* d = row(j);
            for (int i = 0; i < w_ - dx; ++i) d[i] = (d[i] & 0xFF00FFFFu) | (d[i + dx] & 0x00FF0000u);
        }
    }

    void melt(int x, int w, int dy) {
        const int x1 = x + w < w_ ? x + w : w_;
        for (int j = h_ - 1; j >= dy; --j) for (int i = x; i < x1; ++i) row(j)[i] = row(j - dy)[i];
    }

    void garble(int w, int h) {
        if (w > w_) w = w_;
        if (h > h_) h = h_;
        const int x = below(w_ - w), y = below(h_ - h);
        for (int j = 0; j < h; ++j) for (int i = 0; i < w; i += 2) {
            const u32 v = (rnd() & 1) ? row(y + j)[x + i] ^ 0x00FFFFFFu : 0xFF000000u;
            row(y + j)[x + i] = v;
            if (i + 1 < w) row(y + j)[x + i + 1] = v;
        }
    }

    u32* px_;
    const u32* clean_;
    int w_, h_;
    u32 seed_;
    u32 line_[MAX_W];
};
}
