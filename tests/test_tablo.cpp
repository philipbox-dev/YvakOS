// Табло: разбор расписания и что видно в какую минуту.
#include "desk/tablo_board.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
using namespace yvak;
using namespace yvak::desk::tablo;
static std::string str(Span s) { return std::string(s.s ? s.s : "", s.n); }
int main() {
    const char* t = "\xEF\xBB\xBF# Школа\r\n10:00 | Физика | каб. 4\r\n08:30|Линейка\nпн-пт 12.15 | Обед | столовая | ГОТОВО\n"
                    "Сегодня 25:00 | не время\nПриносите сменку\nсб-пн 09:00 | Кружок\nпн,ср 09:30 | Хор\nабв 09:30 | мимо\n";
    static Board b;
    parse(t, (int)strlen(t), b);
    assert(str(b.title) == "Школа" && b.n == 5 && b.nnews == 3);
    assert(b.rows[0].minute == 510 && str(b.rows[0].what) == "Линейка" && b.rows[0].where.n == 0);
    assert(str(b.rows[4].status) == "ГОТОВО" && b.rows[4].days == 0x1F && b.rows[4].minute == 735);
    assert(b.rows[1].days == ((1 << 5) | (1 << 6) | 1) && b.rows[2].days == 5);
    Shown s[8];
    // Вторник, 08:40: линейка идёт, физика через 80 минут, обед позже, дальше среда.
    int n = visible(b, 1, 520, s, 8);
    assert(n == 7 && s[0].phase == PH_NOW && s[1].phase == PH_LATER && s[1].left == 80 && s[3].phase == PH_TOMORROW);
    n = visible(b, 1, 560, s, 8);
    assert(s[0].phase == PH_NOW && s[1].phase == PH_SOON && s[1].left == 40);
    // Последнее дело дня через два часа уходит, остаётся завтра.
    n = visible(b, 1, 735 + 119, s, 8); assert(s[0].phase == PH_NOW && str(s[0].row->what) == "Обед");
    n = visible(b, 1, 735 + 120, s, 8); assert(s[0].phase == PH_TOMORROW);
    assert(visible(b, 1, 520, s, 2) == 2);
    u32 c[8];
    toCells({ "Ёж z", 6 }, c, 6);
    assert(c[0] == 0x401 && c[1] == 0x416 && c[2] == ' ' && c[3] == 'Z' && c[4] == ' ' && c[5] == ' ');
    parse("", 0, b); assert(!b.n && !visible(b, 0, 0, s, 8));
    puts("test_tablo: ok");
}
