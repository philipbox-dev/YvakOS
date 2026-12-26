// ЫвакОС - пропорциональные шрифты интерфейса (YKF2: Inter + JetBrains Mono).
#pragma once
#include "core.hpp"

namespace yvak::ui {
struct Face;

enum Family { SANS = 0, MONO = 1 };
enum Weight { THIN = 200, LIGHT = 300, REGULAR = 400, MEDIUM = 500, SEMIBOLD = 600, BOLD = 700 };

bool fontsInit();

// Тот же шрифт в k раз крупнее или nullptr, если такого кегля нет в наборе.
const Face* scaledFace(const Face* f, int k);
const Face* font(int size, int weight = REGULAR, int family = SANS);

int faceSize(const Face* f);
int ascent(const Face* f);
int descent(const Face* f);
int lineHeight(const Face* f);

int textWidth(const Face* f, const char* s, int len = -1);

int advance64(const Face* f, u32 cp);

int fitBytes(const Face* f, const char* s, int len, int maxW);

int hitTest(const Face* f, const char* s, int len, int x);

int caretX(const Face* f, const char* s, int len, int off);

struct Glyph {
    const u8* bmp;
    int w, h;
    int bx, by;
    int adv64;
};
bool glyph(const Face* f, u32 cp, Glyph& out);
int  kern64(const Face* f, u32 left, u32 right);

int  utf8Decode(const char* s, int len, u32& cp);
int  utf8Encode(u32 cp, char* out);
int  utf8Prev(const char* s, int off);
int  utf8Next(const char* s, int len, int off);
}
