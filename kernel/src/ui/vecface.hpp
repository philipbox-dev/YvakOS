// ЫвакОС - векторные шрифты в интерфейсе: набор из образа (tools/genfonts.py) и файлы,
// которые поставил человек. Начертание получают обычным font(кегль, вес, семейство).
#pragma once
#include "text.hpp"

namespace yvak::ui {
constexpr int VEC_FAMILY = 16;                  // семейства меньше этого - растровые SANS и MONO
constexpr int MAX_VEC_FAMILIES = 96, MAX_VEC_SIZE = 400;

int  vecFamilies();                             // сколько всего, номера VEC_FAMILY + 0..n-1
const char* vecFamilyName(int family);          // пустая строка - такого нет
bool vecFamilyMono(int family);
bool vecFamilyOwn(int family);                  // поставлен человеком
int  vecFamilyByName(const char* name);         // -1 - нет такого
// Поставить шрифт из файла. Данные копируются. Возвращает семейство или -1, why - причина.
int  vecAddFont(const u8* data, u64 n, const char** why);

// Для text.cpp.
struct VecFace;
VecFace* vecFace(int size, int weight, int family);
struct VecMetrics { int ascent, descent, line, spaceAdv, weight; };
VecMetrics vecMetrics(const VecFace* v);
bool vecGlyph(VecFace* v, u32 cp, Glyph& out);  // false - в шрифте такой буквы нет
}
