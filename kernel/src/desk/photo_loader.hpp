// ЫвакОС - загрузка картинок вне потока интерфейса.
//
// Снимок с телефона на 12 мегапикселей разбирается сотни миллисекунд. Пока это делалось
// прямо в окне, стол вставал на каждом фото. Теперь файл читает один поток, разбирают и
// уменьшают другие, а окно по таймеру забирает готовое.
#pragma once
#include "desk.hpp"

namespace yvak::desk::photoload {
enum Kind : u8 {
    P_VIEW,     // картинка целиком и её копия, вписанная в прямоугольник
    P_COVER,    // миниатюра ровно w на h, лишнее обрезано
    P_FIT,      // миниатюра с пропорциями, большая сторона не длиннее w
};
struct Done {
    u64 key = 0;
    bool ok = false;
    Surface full;    // только у P_VIEW
    Surface small;   // у P_VIEW пусто, если уменьшать не нужно
};

// Во сколько раз уменьшить картинку, чтобы она влезла. Маленькая не растягивается.
inline float fitScale(int iw, int ih, int bw, int bh) {
    if (iw <= 0 || ih <= 0) return 1;
    float sx = (float)bw / iw, sy = (float)bh / ih;
    float s = sx < sy ? sx : sy;
    return s > 1 ? 1 : s;
}
inline int scaled(int v, float s) { int r = (int)(v * s + 0.5f); return r < 1 ? 1 : r; }

// owner - кто просит (окно), w и h в логических точках. Возвращает ключ, 0 - не взяли,
// попробуйте позже. urgent встаёт впереди очереди.
u64 request(const void* owner, fs::Node* f, Kind kind, int w, int h, int scale, bool urgent);
// Забрать готовое. Поверхности дальше освобождает тот, кто забрал.
bool take(const void* owner, Done& out);
// Больше не нужно: просьба выкидывается, а если уже в работе - выкидывается результат.
void cancel(const void* owner, u64 key);
void cancelAll(const void* owner);
// Хватает ли памяти держать соседний снимок наготове.
bool roomForSpare();
}
