// ЫвакОС - зима: настройки, календарь, салют в новогоднюю ночь и живые зимние обои.
// Сам снег считает и рисует ui/winter.cpp.
#pragma once
#include "desk.hpp"

namespace yvak::desk {
bool winterNow();                       // включена и сезон подходит
void applyWinter();                     // перечитать настройки
void winterTick();                      // календарь: сезон, новогодняя ночь
void winterAction(const char* what);    // кнопки на странице настроек: "cat", "fire"

// Живые сцены вместо обоев (настройка wall.scene).
enum WallScene { SCENE_NONE, SCENE_EVENING, SCENE_AURORA, SCENE_COUNT };
void applyWallScene();
void wallSceneTick();
bool wallSceneOn();
void paintWallScene(ui::Surface& s, int scene);     // неподвижный кадр

// Ёлка с огнями: гаджет рабочего стола. Щелчок меняет огни.
void treePaint(ui::Painter& p, ui::Rect r, void* st);
void treeTick(void* st);
bool treeClick(ui::Rect r, int x, int y, void* st);
struct TreeState { float t; int mode; yvak::u64 last; };
}
