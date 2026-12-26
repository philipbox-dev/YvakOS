// ЫвакОС - Доска: штрихи, ластик, отмена.
#include <cassert>
#include <cstdio>
#include "desk/board_model.hpp"

using namespace yvak::desk::board;

int main() {
    Page pg;
    // Горизонтальная линия пером из 11 точек через 10 точек экрана.
    int s = pg.begin(T_PEN, 0xFF000000, 4 * SUB, Pt{ 0, 0 });
    for (int i = 1; i <= 10; ++i) pg.extend(s, Pt{ i * 10 * SUB, 0 });
    pg.commit(s);
    assert(pg.strokes[s]->pts.n == 11 && pg.alive() == 1);
    assert(!pg.extend(s, Pt{ 100 * SUB + 3, 0 }));      // ближе точки - не нужна

    // Ластик в середине режет штрих на два.
    Action* a = nullptr;
    assert(pg.erase(Pt{ 50 * SUB, 0 }, 6 * SUB, a));
    pg.finishErase(a);
    assert(pg.alive() == 2);
    assert(!pg.strokes[s]->alive);

    // Отмена ластика возвращает целый штрих, повтор режет снова.
    pg.undoOne();
    assert(pg.alive() == 1 && pg.strokes[s]->alive);
    pg.redoOne();
    assert(pg.alive() == 2);

    // Фигуры: прямоугольник стирается целиком при касании стороны, середина пустая.
    int r = pg.begin(T_RECT, 0xFFFF0000, 4 * SUB, Pt{ 0, 100 * SUB });
    pg.extend(r, Pt{ 200 * SUB, 300 * SUB });
    pg.commit(r);
    Action* b = nullptr;
    assert(!pg.erase(Pt{ 100 * SUB, 200 * SUB }, 5 * SUB, b));   // центр
    assert(pg.erase(Pt{ 100 * SUB, 100 * SUB }, 5 * SUB, b));    // верхняя сторона
    pg.finishErase(b);
    assert(!pg.strokes[r]->alive);

    // Эллипс: контур стирается, центр нет.
    int e = pg.begin(T_ELLIPSE, 0xFF0000FF, 4 * SUB, Pt{ 1000 * SUB, 0 });
    pg.extend(e, Pt{ 1200 * SUB, 100 * SUB });
    pg.commit(e);
    Action* c = nullptr;
    assert(!pg.erase(Pt{ 1100 * SUB, 50 * SUB }, 4 * SUB, c));
    assert(pg.erase(Pt{ 1200 * SUB, 50 * SUB }, 4 * SUB, c));
    pg.finishErase(c);

    // Очистка одним действием и её отмена.
    int before = pg.alive();
    pg.clearAll();
    assert(pg.alive() == 0);
    pg.undoOne();
    assert(pg.alive() == before);

    // Новый штрих сбрасывает повтор.
    pg.undoOne();
    assert(pg.canRedo());
    int n2 = pg.begin(T_PEN, 0, SUB, Pt{ 0, 0 });
    pg.commit(n2);
    assert(!pg.canRedo());

    // Предел истории не течёт.
    for (int i = 0; i < MAX_UNDO + 50; ++i) { int k = pg.begin(T_PEN, 0, SUB, Pt{ i, i }); pg.commit(k); }
    assert(pg.nUndo == MAX_UNDO);
    puts("test_board: ok");
    return 0;
}
