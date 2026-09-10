// Тест отсечения графических примитивов. Собирает НАСТОЯЩИЙ kernel/src/framebuffer.cpp
// под хост и проверяет, что ни один примитив не пишет за пределы буфера - ни при
// отрицательных координатах (окно уехало за левый край), ни при вылете за правый.
//
// Именно этот класс ошибок давал "обрезанный край окна появляется с другой
// стороны экрана": запись за конец строки просто продолжалась со следующей.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../kernel/src/framebuffer.hpp"

using namespace yvak;

static int g_fail = 0;
#define CHECK(cond, ...) do { if (!(cond)) { printf("  ПРОВАЛ: "); printf(__VA_ARGS__); printf("\n"); ++g_fail; } } while (0)

constexpr u64 W = 100, H = 50, PITCH = W * 4;
constexpr u64 GUARD = 8192;                 // защитные поля до и после буфера
static u8* g_mem = nullptr;
static u8* g_fbmem = nullptr;

static void resetBuf() {
    memset(g_mem, 0xAA, GUARD * 2 + PITCH * H);
    memset(g_fbmem, 0x00, PITCH * H);
}
static bool guardsIntact() {
    for (u64 i = 0; i < GUARD; ++i)
        if (g_mem[i] != 0xAA || g_fbmem[PITCH * H + i] != 0xAA) return false;
    return true;
}
// Сколько пикселей внутри буфера изменилось.
static u64 touched() {
    u64 n = 0;
    auto* p = reinterpret_cast<u32*>(g_fbmem);
    for (u64 i = 0; i < W * H; ++i) if (p[i]) ++n;
    return n;
}

int main() {
    g_mem = static_cast<u8*>(malloc(GUARD * 2 + PITCH * H));
    g_fbmem = g_mem + GUARD;
    resetBuf();
    if (!fb::initRaw(g_fbmem, W, H, PITCH, 32, 16, 8, 0)) { printf("initRaw не удался\n"); return 1; }

    const u32 C = 0x00FF00FF;

    printf("1. fillRect целиком слева за экраном (окно утащили за левый край)\n");
    resetBuf(); fb::fillRect((u64)(i64)-500, 10, 100, 10, C);
    CHECK(guardsIntact(), "запись вышла за буфер");
    CHECK(touched() == 0, "нарисовано %llu пикселей вместо 0", (unsigned long long)touched());

    printf("2. fillRect частично слева: видна должна быть только правая часть\n");
    resetBuf(); fb::fillRect((u64)(i64)-30, 0, 50, 10, C);
    CHECK(guardsIntact(), "запись вышла за буфер");
    CHECK(touched() == 20 * 10, "нарисовано %llu, ожидалось 200", (unsigned long long)touched());
    {   // ключевая проверка: НИЧЕГО не должно оказаться у правого края
        auto* row = reinterpret_cast<u32*>(g_fbmem);
        CHECK(row[W - 1] == 0, "пиксель заехал на противоположный край строки");
    }

    printf("3. fillRect за правым краем: остаток не должен переехать на следующую строку\n");
    resetBuf(); fb::fillRect(90, 0, 50, 1, C);
    CHECK(guardsIntact(), "запись вышла за буфер");
    CHECK(touched() == 10, "нарисовано %llu, ожидалось 10", (unsigned long long)touched());
    {
        auto* row1 = reinterpret_cast<u32*>(g_fbmem + PITCH);
        CHECK(row1[0] == 0, "хвост строки уехал в начало следующей - это и есть тот самый баг");
    }

    printf("4. fillRect ниже экрана\n");
    resetBuf(); fb::fillRect(0, 200, 10, 10, C);
    CHECK(guardsIntact(), "запись вышла за буфер");
    CHECK(touched() == 0, "нарисовано %llu вместо 0", (unsigned long long)touched());

    printf("5. putPixel/blendPixel с отрицательными координатами\n");
    resetBuf();
    fb::putPixel((u64)(i64)-1, 0, C);
    fb::putPixel(0, (u64)(i64)-1, C);
    fb::putPixel(W, 0, C);
    fb::putPixel(0, H, C);
    fb::blendPixel((u64)(i64)-5, (u64)(i64)-5, C, 200);
    CHECK(guardsIntact(), "запись вышла за буфер");
    CHECK(touched() == 0, "нарисовано %llu вместо 0", (unsigned long long)touched());

    printf("6. Прямоугольник отсечения реально ограничивает\n");
    resetBuf(); fb::setClip(10, 10, 20, 20); fb::fillRect(0, 0, W, H, C);
    CHECK(guardsIntact(), "запись вышла за буфер");
    CHECK(touched() == 100, "нарисовано %llu, ожидалось 100 (10x10)", (unsigned long long)touched());
    fb::resetClip();

    printf("7. clipTo не выпускает диапазон за буфер ни при каких входных данных\n");
    fb::resetClip();
    for (i64 x = -200; x <= 200; x += 7)
        for (i64 y = -120; y <= 120; y += 11) {
            i64 cx = x, cy = y, cw = 137, ch = 91;
            if (!fb::clipTo(cx, cy, cw, ch)) continue;
            CHECK(cx >= 0 && cy >= 0 && cx + cw <= (i64)W && cy + ch <= (i64)H,
                  "clipTo(%lld,%lld) отдал %lld,%lld %lldx%lld", (long long)x, (long long)y,
                  (long long)cx, (long long)cy, (long long)cw, (long long)ch);
        }

    printf("8. Скруглённый прямоугольник и тень частично за краем\n");
    resetBuf();
    fb::fillRoundedRect((u64)(i64)-20, (u64)(i64)-20, 60, 60, 8, C);
    fb::drawSoftShadow((u64)(i64)-10, 45, 80, 40, 8, 70, 4);
    fb::fillRoundedRect(80, 40, 60, 60, 8, C);
    CHECK(guardsIntact(), "запись вышла за буфер");

    // ---- Холст программы: тот самый случай с "краем на другой стороне" ----
    const int SW = 40, SH = 20;
    static u32 canvas[SW * SH];
    for (int i = 0; i < SW * SH; ++i) canvas[i] = 0x11223344;

    printf("9. Холст окна, уехавшего за правый край\n");
    resetBuf();
    fb::blitScaled(80, 5, 60, 30, canvas, SW, SH);     // 20 столбцов торчат наружу
    CHECK(guardsIntact(), "запись вышла за буфер");
    {
        auto* rows = reinterpret_cast<u32*>(g_fbmem);
        bool wrapped = false;
        for (u64 y = 5; y < 35 && y < H; ++y)
            if (rows[y * W + 0] != 0 || rows[y * W + 1] != 0) wrapped = true;
        CHECK(!wrapped, "хвост строки завернулся на левый край - ровно тот баг");
        CHECK(rows[5 * W + 99] != 0, "правый видимый столбец не нарисован");
    }

    printf("10. Холст окна, уехавшего за левый край\n");
    resetBuf();
    fb::blitScaled(-40, 5, 60, 30, canvas, SW, SH);
    CHECK(guardsIntact(), "запись вышла за буфер");
    {
        auto* rows = reinterpret_cast<u32*>(g_fbmem);
        CHECK(rows[5 * W + 0] != 0, "видимая часть холста не нарисована");
        CHECK(rows[5 * W + 25] == 0, "нарисовано правее, чем должно быть");
    }

    printf("11. Холст целиком за экраном и с отрицательным Y\n");
    resetBuf();
    fb::blitScaled(-500, -500, 60, 30, canvas, SW, SH);
    fb::blitScaled(500, 500, 60, 30, canvas, SW, SH);
    fb::blitScaled(-10, -10, 400, 400, canvas, SW, SH);   // сильно больше экрана
    CHECK(guardsIntact(), "запись вышла за буфер");

    if (g_fail == 0) printf("\nВСЕ ПРОВЕРКИ ПРОЙДЕНЫ\n");
    else             printf("\nПРОВАЛОВ: %d\n", g_fail);
    return g_fail ? 1 : 0;
}
