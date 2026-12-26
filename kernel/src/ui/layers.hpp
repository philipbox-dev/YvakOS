// ЫвакОС - кадр как список слоёв (этап Г0). Оконный менеджер решает, что видно и в каком
// порядке, и складывает это в список: обои, тени, окна, окна в анимации. Исполняет список
// бэкенд. Сейчас он один, процессорный (backend_cpu.cpp); следующий будет на видеокарте, и
// оконному менеджеру для этого ничего менять не придётся.
//
// Все прямоугольники в слоях уже в настоящих пикселях кадра монитора: масштаб и смещение
// монитора wm учитывает сам, бэкенду об экранах знать незачем. Исключение одно: деформация
// окна (лампа, приближение) описана в логических точках, поэтому у неё есть logical и k.
#pragma once
#include "core.hpp"
#include "warp.hpp"
#include "liquid.hpp"

namespace yvak::ui {
namespace closefx { struct State; }
constexpr int LAYER_MAX_RADIUS = 64;   // больше радиус скругления не бывает, в пикселях (пилюля на 200%)

enum LayerKind : u8 {
    LAYER_WALL,      // обои или сплошной цвет, если обоев нет
    LAYER_SHADOW,    // тень окна: одноцветный прямоугольник, жёсткий или размытый (soft)
    LAYER_WINDOW,    // поверхность окна со скруглёнными углами
    LAYER_WARP,      // окно в анимации: строки растянуты по таблице деформации
    LAYER_FX,        // окно в эффекте закрытия (closefx.hpp), frame - окно до эффекта
};

struct Layer {
    LayerKind kind = LAYER_WALL;
    Rect clip;                      // что из слоя рисовать
    Rect frame;                     // окно или тень целиком
    const Surface* surf = nullptr;  // окно
    const Warp* warp = nullptr;     // окно в анимации
    const closefx::State* fx = nullptr;
    float fxTime = 0;               // секунды от начала эффекта
    u32 color = 0;                  // тень и обои без картинки, уже с премультипликацией
    int radius = 0;                 // скругление в пикселях, 0 - без углов
    u8 opacity = 255;
    bool opaque = false;            // в поверхности нет прозрачных точек, строки можно копировать
    const liquid::Pane* pane = nullptr;     // стекло: что под ним, уже собрано и размыто
    const liquid::Look* look = nullptr;
    int soft = 0;                   // тень: ширина размытия в пикселях, 0 - жёсткая
    Rect hole;                      // тень: внутри непрозрачное окно, тут её не видно
    bool material = false;          // под окном не кадр, а подложка темы (стекло, дерево)
};

// Куда рисует бэкенд: кадр одного монитора и его обои с подложкой.
struct LayerTarget {
    Surface back, wall, mica;
    bool hasWall = false, hasMica = false;
    Rect logical;                   // где монитор на общем холсте, в точках
    int k = 1;                      // пикселей на точку
};

// Слоёв в кадре бывает много (каждое окно режется на видимые куски), поэтому список
// не растёт, а сбрасывается в бэкенд, когда кончилось место. Порядок рисования при этом
// не меняется: всё, что уже в списке, лежит ниже нового.
template <int N, typename Sink>
struct LayerList {
    Layer items[N];
    int count = 0;
    Sink sink;

    void add(const Layer& l) {
        if (l.clip.empty()) return;
        if (count == N) flush();
        items[count++] = l;
    }
    void flush() {
        if (count) sink(items, count);
        count = 0;
    }
};
}
