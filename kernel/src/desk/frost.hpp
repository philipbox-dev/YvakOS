// ЫвакОС - замёрзшее стекло: иней растёт от краёв, стирается курсором, по протёртому
// сбегают капли, а потом всё снова затягивает. Под инеем картинка размыта, под пальцем чёткая.
#pragma once
#include "desk.hpp"

namespace yvak::desk {
class Frost {
public:
    static constexpr int MAX_DIRTY = 24;
    ~Frost() { release(); }
    bool freeze(const Surface& sharp);              // sharp остаётся у хозяина и должна жить дольше
    void release();
    bool ready() const { return out_.px != nullptr; }
    const Surface& picture() const { return out_; }

    void wipe(float x, float y, float r);           // в точках экрана
    void chill();                                   // холодный порыв: иней гуще
    void melt(float x, float y);                    // растаять от этого места
    // Двигает мир и пересобирает тронутое. Возвращает, что перерисовать.
    int  tick(ui::Rect* dirty, int cap);

private:
    static constexpr int CELL = 3, MAX_DROPS = 28;  // точек экрана на клетку инея
    const Surface* sharp_ = nullptr;
    Surface ice_, out_;                             // в ice_ вместо альфы лежит, как охотно тут мёрзнет
    float *level_ = nullptr, *goal_ = nullptr;
    int gw_ = 0, gh_ = 0;
    u64 last_ = 0, born_ = 0;
    float lastX_ = -1, lastY_ = -1;
    int phase_ = 0;
    bool melting_ = false;
    float mx_ = 0, my_ = 0, thaw_ = 0;
    struct Drop { float x, y, v, left, pause; bool on; } drop_[MAX_DROPS] = {};
    ui::Rect touched_[MAX_DIRTY];
    int nTouched_ = 0;

    void touch(ui::Rect r);
    void rub(float x, float y, float r);
    void compose(ui::Rect r);
    void makeIce();
    static void composeRows(int piece, int worker, void* ctx);
};
}
