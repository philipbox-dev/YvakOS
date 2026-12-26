// Что TCP успел принять дальше дыры. Сами байты лежат прямо в кольце приёма на своих
// местах, а тут только границы: так очередь вне порядка равна всему окну, а не
// шестнадцати пакетам, и хватает её же на блоки SACK.
#pragma once
#ifndef TCP_RANGES_HOST
#include "internal.hpp"
#endif

namespace yvak::net {
struct SeqRange { u32 seq, end; };
constexpr int SEQ_RANGES = 8;

inline bool seqBefore(u32 a, u32 b) { return (i32)(a - b) < 0; }
inline bool seqNoLater(u32 a, u32 b) { return (i32)(a - b) <= 0; }

// Новый кусок встаёт первым: RFC 2018 просит начинать SACK со свежего блока.
// Если мест нет, забывается самый старый, сервер его просто перешлёт.
inline void rangeAdd(SeqRange* r, int& n, u32 seq, u32 end) {
    int kept = 0;
    SeqRange old[SEQ_RANGES];
    for (int i = 0; i < n; ++i) {
        bool touches = seqNoLater(r[i].seq, end) && seqNoLater(seq, r[i].end);
        if (!touches) { old[kept++] = r[i]; continue; }
        if (seqBefore(r[i].seq, seq)) seq = r[i].seq;
        if (seqBefore(end, r[i].end)) end = r[i].end;
    }
    r[0] = SeqRange{seq, end};
    n = 1;
    for (int i = 0; i < kept && n < SEQ_RANGES; ++i) r[n++] = old[i];
}

// Подбирает всё, что примкнуло к границе next. Возвращает новую границу.
inline u32 rangeDrain(SeqRange* r, int& n, u32 next) {
    for (bool moved = true; moved;) {
        moved = false;
        int kept = 0;
        for (int i = 0; i < n; ++i) {
            if (!seqNoLater(r[i].seq, next)) { r[kept++] = r[i]; continue; }
            if (seqBefore(next, r[i].end)) next = r[i].end;
            moved = true;
        }
        n = kept;
    }
    return next;
}
}
